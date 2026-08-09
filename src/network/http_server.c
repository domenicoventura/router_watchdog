#include "http_server.h"

#include <esp_ota_ops.h>
#include <esp_system.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <string.h>

#include "config.h"
#include "storage/config_store.h"
#include "system/logger.h"
#include "web/webpage.h"

// ---------------------------------------------------------------------------
// constant-time comparison (HTTP Basic auth)
// ---------------------------------------------------------------------------

// Compares up to n bytes and reports the result through `diff` so the number
// of matching bytes is independent of timing. Returns false when either input
// is longer than the limit (the caller must reject the request regardless of
// the value of `diff`).
static bool ct_memeq(const char *a, const char *b, size_t n, volatile unsigned *diff) {
  size_t la = strnlen(a, n + 1);
  size_t lb = strnlen(b, n + 1);
  volatile unsigned d = (unsigned)(la ^ lb);
  for (size_t i = 0; i < n; i++) {
    const char ca = i < la ? a[i] : 0;
    const char cb = i < lb ? b[i] : 0;
    d |= (unsigned)(ca ^ cb);
  }
  *diff = d;
  return la <= n && lb <= n;
}

static http_server_t g_http;
static app_t *g_app_ctx = NULL;

// ---------------------------------------------------------------------------
// base64 (HTTP Basic auth)
// ---------------------------------------------------------------------------

static bool base64_decode(const char *in, char *out, size_t out_cap, size_t *out_len) {
  static const char *T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t il = strlen(in);
  if (il % 4 != 0) return false;
  size_t oi = 0;
  int val = 0, bits = 0;
  for (size_t i = 0; i < il; i++) {
    char c = in[i];
    if (c == '=') break;
    const char *f = strchr(T, c);
    if (f == NULL) return false;
    val = (val << 6) | (int)(f - T);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (oi >= out_cap) return false;
      out[oi++] = (char)((val >> bits) & 0xff);
    }
  }
  *out_len = oi;
  return true;
}

bool http_auth_ok(httpd_req_t *req, const char *user, const char *pass) {
  char hdr[160];
  if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof(hdr)) != ESP_OK)
    return false;
  if (strncmp(hdr, "Basic ", 6) != 0) return false;
  char decoded[128] = {0};
  size_t dlen = 0;
  if (!base64_decode(hdr + 6, decoded, sizeof(decoded), &dlen)) return false;
  if (dlen >= sizeof(decoded)) return false;  // guard before NUL-terminating
  decoded[dlen] = '\0';
  // Compare in constant time. Credentials longer than the buffer are
  // rejected: the loop above still ran over the full width, so its timing
  // does not leak the password length. Both buffers are zero-filled so the
  // bytes past the NULs are deterministic.
  char want[128] = {0};
  const int want_len = snprintf(want, sizeof(want), "%s:%s", user, pass);
  if (want_len < 0 || (size_t)want_len >= sizeof(want)) return false;
  volatile unsigned diff = 0;
  const bool wellformed = ct_memeq(decoded, want, sizeof(want), &diff);
  return wellformed && diff == 0;
}

static const char *status_str(int code) {
  switch (code) {
    case 200: return "200 OK";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 404: return "404 Not Found";
    case 409: return "409 Conflict";
    case 413: return "413 Payload Too Large";
    case 500: return "500 Internal Server Error";
    default: return "200 OK";
  }
}

esp_err_t http_respond(httpd_req_t *req, int code, const char *content_type,
                       const char *body) {
  httpd_resp_set_status(req, status_str(code));
  httpd_resp_set_type(req, content_type);
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  if (code == 401) {
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"network-recovery\"");
  }
  if (body != NULL) return httpd_resp_sendstr(req, body);
  return httpd_resp_send(req, NULL, 0);
}

static esp_err_t respond_unauthorized(httpd_req_t *req) {
  return http_respond(req, 401, "text/plain", "Unauthorized");
}

// ---------------------------------------------------------------------------
// body reading (bounded)
// ---------------------------------------------------------------------------

static size_t read_body(httpd_req_t *req, char *buf, size_t len) {
  size_t got = 0;
  while (got < len) {
    int r = httpd_req_recv(req, buf + got, len - got);
    if (r <= 0) break;
    got += (size_t)r;
  }
  return got;
}

// ---------------------------------------------------------------------------
// route wrapper
// ---------------------------------------------------------------------------

typedef esp_err_t (*handler_fn)(app_t *app, httpd_req_t *req, const char *body,
                                size_t body_len);

typedef struct {
  const char *uri;
  httpd_method_t method;
  bool auth;
  handler_fn fn;
} http_route_t;

static const http_route_t kRoutes[] = {
    {"/api/status", HTTP_GET, false, app_handle_status},
    {"/api/config", HTTP_GET, true, app_handle_get_config},
    {"/api/config", HTTP_POST, true, app_handle_post_config},
    {"/api/relay/on", HTTP_POST, true, app_handle_relay_on},
    {"/api/relay/off", HTTP_POST, true, app_handle_relay_off},
    {"/api/relay/toggle", HTTP_POST, true, app_handle_relay_toggle},
    {"/api/relay/reboot", HTTP_POST, true, app_handle_relay_reboot},
    {"/api/watchdog", HTTP_GET, false, app_handle_get_watchdog},
    {"/api/watchdog", HTTP_POST, true, app_handle_post_watchdog},
    {"/api/watchdog/reset", HTTP_POST, true, app_handle_watchdog_reset},
    {"/api/events", HTTP_GET, false, app_handle_events},
    {"/api/events/clear", HTTP_POST, true, app_handle_events_clear},
    {"/api/reboot-device", HTTP_POST, true, app_handle_reboot_device},
    {"/api/factory-reset", HTTP_POST, true, app_handle_factory_reset},
};
#define NUM_ROUTES (sizeof(kRoutes) / sizeof(kRoutes[0]))

static esp_err_t route_handler(httpd_req_t *req) {
  const http_route_t *route = (const http_route_t *)req->user_ctx;
  if (route->auth && !http_auth_ok(req, g_http.user, g_http.pass)) {
    return respond_unauthorized(req);
  }

  if (route->method == HTTP_GET) {
    return route->fn(g_app_ctx, req, NULL, 0);
  }

  // POST: read the body, bounded.
  size_t cl = (size_t)req->content_len;
  if (cl > MAX_BODY_SIZE) {
    return http_respond(req, 413, "text/plain", "Payload Too Large");
  }
  if (cl == 0) {
    return route->fn(g_app_ctx, req, "", 0);
  }
  char *body = malloc(cl + 1);
  if (body == NULL) return http_respond(req, 500, "text/plain", "Out of memory");
  if (read_body(req, body, cl) != cl) {
    free(body);
    return http_respond(req, 400, "text/plain", "Body read failed");
  }
  body[cl] = '\0';
  esp_err_t r = route->fn(g_app_ctx, req, body, cl);
  free(body);
  return r;
}

// ---------------------------------------------------------------------------
// static index page
// ---------------------------------------------------------------------------

static esp_err_t index_handler(httpd_req_t *req) {
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_sendstr(req, index_html);
}

// ---------------------------------------------------------------------------
// OTA (streams the body into the other app partition)
// ---------------------------------------------------------------------------

static esp_err_t ota_handler(httpd_req_t *req) {
  if (!http_auth_ok(req, g_http.user, g_http.pass)) return respond_unauthorized(req);

  if (g_app_ctx == NULL || app_relay_busy(g_app_ctx) || g_http.maintenance) {
    return http_respond(req, 409, "text/plain", "Conflict: relay busy or maintenance");
  }
  if (req->content_len <= 0 || (size_t)req->content_len > MAX_OTA_SIZE) {
    return http_respond(req, 413, "text/plain", "Payload Too Large");
  }

  const esp_partition_t *upd = esp_ota_get_next_update_partition(NULL);
  if (upd == NULL) {
    LOG_E("ota", "no OTA partition");
    return http_respond(req, 500, "text/plain", "No OTA partition");
  }
  esp_ota_handle_t handle;
  esp_err_t err = esp_ota_begin(upd, (size_t)req->content_len, &handle);
  if (err != ESP_OK) {
    LOG_E("ota", "esp_ota_begin failed (%s)", esp_err_to_name(err));
    return http_respond(req, 500, "text/plain", "Update begin failed");
  }

  app_notify_ota_start(g_app_ctx);
  g_http.maintenance = true;
  LOG_I("ota", "OTA upload started (%d bytes)", (int)req->content_len);

  char buf[4096];
  size_t remaining = (size_t)req->content_len;
  while (remaining > 0) {
    size_t want = remaining < sizeof(buf) ? remaining : sizeof(buf);
    int r = httpd_req_recv(req, buf, want);
    if (r <= 0) {
      LOG_E("ota", "connection aborted mid-upload");
      esp_ota_abort(handle);
      app_notify_ota_failed(g_app_ctx, "upload aborted");
      g_http.maintenance = false;
      return http_respond(req, 400, "text/plain", "Upload aborted");
    }
    err = esp_ota_write(handle, buf, (size_t)r);
    if (err != ESP_OK) {
      LOG_E("ota", "esp_ota_write failed (%s)", esp_err_to_name(err));
      esp_ota_abort(handle);
      app_notify_ota_failed(g_app_ctx, "write failed");
      g_http.maintenance = false;
      return http_respond(req, 500, "text/plain", "Write failed");
    }
    remaining -= (size_t)r;
  }

  err = esp_ota_end(handle);
  if (err != ESP_OK) {
    LOG_E("ota", "esp_ota_end failed (%s)", esp_err_to_name(err));
    app_notify_ota_failed(g_app_ctx, "image invalid");
    g_http.maintenance = false;
    return http_respond(req, 500, "text/plain", "Image invalid");
  }
  err = esp_ota_set_boot_partition(upd);
  if (err != ESP_OK) {
    LOG_E("ota", "esp_ota_set_boot_partition failed (%s)", esp_err_to_name(err));
    app_notify_ota_failed(g_app_ctx, "set boot partition failed");
    g_http.maintenance = false;
    return http_respond(req, 500, "text/plain", "Set boot partition failed");
  }

  app_notify_ota_end(g_app_ctx);
  g_http.maintenance = false;
  LOG_I("ota", "OTA complete, rebooting");
  // Make the upload visible outside this request before the reboot kills the
  // connection: persist the event log now and wait for the broker to ack the
  // ota_end publish (offline: buffered, returns immediately).
  app_flush_events_and_mqtt(g_app_ctx);
  http_respond(req, 200, "text/plain", "OK");
  app_stage_reset(g_app_ctx, RESET_OTA);
  esp_restart();
  return ESP_OK;
}

// ---------------------------------------------------------------------------
// lifecycle
// ---------------------------------------------------------------------------

void http_server_set_auth(http_server_t *s, const char *user, const char *pass) {
  snprintf(s->user, sizeof(s->user), "%s", user != NULL ? user : "admin");
  snprintf(s->pass, sizeof(s->pass), "%s", pass != NULL ? pass : "");
}

bool http_server_maintenance(const http_server_t *s) { return s->maintenance; }

http_server_t *http_server_get(void) { return &g_http; }

void http_server_init(http_server_t *s, app_t *app, const tls_credentials_t *credentials) {
  g_app_ctx = app;
  s->server = NULL;
  s->maintenance = false;
  s->tls_ready = false;
  if (credentials == NULL || credentials->cert_pem == NULL || credentials->key_pem == NULL) {
    LOG_E("https", "TLS credentials unavailable");
    return;
  }

  httpd_ssl_config_t cfg = HTTPD_SSL_CONFIG_DEFAULT();
  cfg.httpd.server_port = HTTPS_PORT;
  cfg.httpd.max_uri_handlers = (int)(NUM_ROUTES + 3);
  cfg.httpd.stack_size = 16384;
  // Mobile browsers (Chrome) open ~6 parallel TLS connections per host. With
  // max_open_sockets=4 + backlog=5 the burst overflows the accept queue, so
  // lwIP RSTs the excess (client sees "connection reset" mid-handshake) and
  // lru_purge kills in-progress sessions (mbedTLS ALLOC_FAILED). Bump both so
  // the whole burst is accepted cleanly.
  cfg.httpd.max_open_sockets = 8;
  cfg.httpd.backlog_conn = 8;
  cfg.httpd.lru_purge_enable = true;
  // The web UI polls every couple of seconds; keep the TCP connection alive so
  // the browser reuses the same socket across polls instead of re-opening it
  // (fewer handshakes -> quieter logs, snappier UI).
  cfg.httpd.keep_alive_enable = true;
  cfg.httpd.keep_alive_idle = 30;
  cfg.httpd.keep_alive_interval = 5;
  cfg.httpd.keep_alive_count = 3;
  cfg.transport_mode = HTTPD_SSL_TRANSPORT_SECURE;
  cfg.port_secure = HTTPS_PORT;
  cfg.servercert = (const uint8_t *)credentials->cert_pem;
  cfg.servercert_len = credentials->cert_len + 1;
  cfg.prvtkey_pem = (const uint8_t *)credentials->key_pem;
  cfg.prvtkey_len = credentials->key_len + 1;

  if (httpd_ssl_start(&s->server, &cfg) != ESP_OK) {
    LOG_E("https", "httpd_ssl_start failed");
    return;
  }

  httpd_uri_t base = {.user_ctx = NULL};
  for (size_t i = 0; i < NUM_ROUTES; i++) {
    httpd_uri_t h = base;
    h.uri = kRoutes[i].uri;
    h.method = kRoutes[i].method;
    h.handler = route_handler;
    h.user_ctx = (void *)&kRoutes[i];
    if (httpd_register_uri_handler(s->server, &h) != ESP_OK) {
      LOG_W("https", "failed to register %s", kRoutes[i].uri);
    }
  }

  httpd_uri_t idx = base;
  idx.uri = "/";
  idx.method = HTTP_GET;
  idx.handler = index_handler;
  if (httpd_register_uri_handler(s->server, &idx) != ESP_OK) {
    LOG_W("https", "failed to register index page");
  }

  httpd_uri_t ota = base;
  ota.uri = "/api/ota";
  ota.method = HTTP_POST;
  ota.handler = ota_handler;
  if (httpd_register_uri_handler(s->server, &ota) != ESP_OK) {
    LOG_W("https", "failed to register /api/ota");
  }

  s->tls_ready = true;
  LOG_I("https", "listening on TLS port %u", (unsigned)HTTPS_PORT);
}
