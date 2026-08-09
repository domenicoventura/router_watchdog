#include "probe_runner.h"

#include <errno.h>
#include <esp_netif.h>
#include <esp_random.h>
#include <fcntl.h>
#include <freertos/task.h>
#include <lwip/inet.h>
#include <lwip/ip_addr.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <ping/ping_sock.h>
#include <string.h>

#include "system/logger.h"
#include "system/mono_time.h"

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------

static bool str_to_ip(const char *host, ip_addr_t *out) {
  return ipaddr_aton(host, out) == 1;
}

// UDP DNS query to the interface's configured DNS server, bounded by timeout.
static bool dns_resolve(const char *host, ip_addr_t *out, uint32_t timeout_ms) {
  esp_netif_t *nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  if (nif == NULL) nif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (nif == NULL) return false;
  esp_netif_dns_info_t dns;
  if (esp_netif_get_dns_info(nif, ESP_NETIF_DNS_MAIN, &dns) != ESP_OK) return false;
  if (dns.ip.type != ESP_IPADDR_TYPE_V4) return false;  // v4-only DNS query

  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) return false;

  // Build a minimal A-record query.
  uint8_t q[300];
  size_t hlen = strlen(host);
  if (hlen == 0 || hlen > 253) {
    close(fd);
    return false;
  }
  uint16_t id = (uint16_t)(esp_random() & 0xffff);
  q[0] = (uint8_t)(id >> 8);
  q[1] = (uint8_t)(id & 0xff);
  q[2] = 0x01;  // RD
  q[3] = 0x00;
  q[4] = 0x00; q[5] = 0x01;  // QDCOUNT
  q[6] = 0x00; q[7] = 0x00;  // ANCOUNT
  q[8] = 0x00; q[9] = 0x00;  // NSCOUNT
  q[10] = 0x00; q[11] = 0x00;  // ARCOUNT
  size_t p = 12;
  const char *s = host;
  while (*s != '\0') {
    const char *dot = strchr(s, '.');
    size_t lbl = dot != NULL ? (size_t)(dot - s) : strlen(s);
    if (lbl == 0 || lbl > 63) {
      close(fd);
      return false;
    }
    q[p++] = (uint8_t)lbl;
    memcpy(q + p, s, lbl);
    p += lbl;
    s += lbl + (dot != NULL ? 1 : 0);
  }
  q[p++] = 0;
  q[p++] = 0x00; q[p++] = 0x01;  // QTYPE A
  q[p++] = 0x00; q[p++] = 0x01;  // QCLASS IN
  size_t qlen = p;

  struct sockaddr_in dst = {0};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(53);
  dst.sin_addr.s_addr = dns.ip.u_addr.ip4.addr;
  if (sendto(fd, q, qlen, 0, (struct sockaddr *)&dst, sizeof(dst)) < 0) {
    close(fd);
    return false;
  }

  bool ok = false;
  uint8_t r[512];
  uint32_t deadline = now_ms() + timeout_ms;
  while (now_ms() < deadline) {
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(fd, &rf);
    struct timeval tv = {0, 200000};  // 200 ms slices to honor the deadline
    int rc = select(fd + 1, &rf, NULL, NULL, &tv);
    if (rc > 0) {
      ssize_t n = recvfrom(fd, r, sizeof(r), 0, NULL, NULL);
      if (n > 0) {
        // Parse: match id, QR + RCODE, then first A answer.
        if ((size_t)n < 12) continue;
        uint16_t rid = (uint16_t)((r[0] << 8) | r[1]);
        uint16_t flags = (uint16_t)((r[2] << 8) | r[3]);
        if (rid != id || (flags & 0x8000) == 0 || (flags & 0x000f) != 0) continue;
        uint16_t ancount = (uint16_t)((r[6] << 8) | r[7]);
        if (ancount == 0) continue;
        size_t qp = 12;
        for (;;) {
          if (qp >= (size_t)n) break;
          uint8_t l = r[qp];
          if (l == 0) { qp++; break; }
          if ((l & 0xc0) == 0xc0) { qp += 2; break; }
          qp += 1 + l;
        }
        qp += 4;
        for (uint16_t i = 0; i < ancount && qp + 12 <= (size_t)n; i++) {
          uint8_t l = r[qp];
          if ((l & 0xc0) == 0xc0) {
            qp += 2;
          } else {
            while (qp < (size_t)n && r[qp] != 0) qp += 1 + r[qp];
            qp++;
          }
          if (qp + 10 > (size_t)n) break;
          uint16_t type = (uint16_t)((r[qp] << 8) | r[qp + 1]);
          qp += 8;  // type+class+ttl
          uint16_t rdlen = (uint16_t)((r[qp] << 8) | r[qp + 1]);
          qp += 2;
          if (type == 1 && rdlen == 4 && qp + 4 <= (size_t)n) {
            out->type = IPADDR_TYPE_V4;
            out->u_addr.ip4.addr = (uint32_t)r[qp] | ((uint32_t)r[qp + 1] << 8) |
                                   ((uint32_t)r[qp + 2] << 16) |
                                   ((uint32_t)r[qp + 3] << 24);
            ok = true;
            break;
          }
          qp += rdlen;
        }
        if (ok) break;
      }
    } else if (rc < 0) {
      break;
    }
  }
  close(fd);
  return ok;
}

static bool resolve_host(const char *host, ip_addr_t *out, uint32_t timeout_ms) {
  if (str_to_ip(host, out)) return true;
  return dns_resolve(host, out, timeout_ms);
}

static bool tcp_probe(const char *host, uint16_t port, uint32_t timeout_ms) {
  ip_addr_t ip;
  if (!resolve_host(host, &ip, timeout_ms)) return false;

  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  int fl = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, fl | O_NONBLOCK);

  struct sockaddr_in a = {0};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = ip.u_addr.ip4.addr;

  int rc = connect(fd, (struct sockaddr *)&a, sizeof(a));
  bool ok = false;
  if (rc == 0) {
    ok = true;
  } else if (errno == EINPROGRESS) {
    fd_set wf;
    FD_ZERO(&wf);
    FD_SET(fd, &wf);
    struct timeval tv = {(time_t)(timeout_ms / 1000),
                         (suseconds_t)((timeout_ms % 1000) * 1000)};
    rc = select(fd + 1, NULL, &wf, NULL, &tv);
    if (rc > 0) {
      int soerr = 0;
      socklen_t sl = sizeof(soerr);
      if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl) == 0) ok = (soerr == 0);
    }
  }
  close(fd);
  return ok;
}

// HTTP GET probe: any valid HTTP status line counts as "alive".
static bool http_probe(const char *host, uint16_t port, const char *url,
                       uint32_t timeout_ms) {
  ip_addr_t ip;
  if (!resolve_host(host, &ip, timeout_ms)) return false;

  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  int fl = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, fl | O_NONBLOCK);

  struct sockaddr_in a = {0};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = ip.u_addr.ip4.addr;

  int rc = connect(fd, (struct sockaddr *)&a, sizeof(a));
  if (rc != 0 && errno != EINPROGRESS) {
    close(fd);
    return false;
  }
  if (rc != 0) {
    fd_set wf;
    FD_ZERO(&wf);
    FD_SET(fd, &wf);
    struct timeval tv = {(time_t)(timeout_ms / 1000),
                         (suseconds_t)((timeout_ms % 1000) * 1000)};
    rc = select(fd + 1, NULL, &wf, NULL, &tv);
    if (rc <= 0) {
      close(fd);
      return false;
    }
    int soerr = 0;
    socklen_t sl = sizeof(soerr);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl) != 0 || soerr != 0) {
      close(fd);
      return false;
    }
  }

  char req[320];
  int req_len = snprintf(req, sizeof(req),
                         "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: NetworkWatchdog/1.0\r\n"
                         "Connection: close\r\n\r\n",
                         url, host);

  uint32_t deadline = now_ms() + timeout_ms;
  size_t sent = 0;
  while (sent < (size_t)req_len && now_ms() < deadline) {
    fd_set wf;
    FD_ZERO(&wf);
    FD_SET(fd, &wf);
    struct timeval tv = {0, 200000};
    if (select(fd + 1, NULL, &wf, NULL, &tv) > 0) {
      ssize_t w = send(fd, req + sent, req_len - sent, 0);
      if (w > 0) {
        sent += (size_t)w;
      } else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        break;
      }
    }
  }

  char resp[256];
  size_t got = 0;
  deadline = now_ms() + timeout_ms;
  while (got < sizeof(resp) - 1 && now_ms() < deadline) {
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(fd, &rf);
    struct timeval tv = {0, 200000};
    if (select(fd + 1, &rf, NULL, NULL, &tv) > 0) {
      ssize_t r = recv(fd, resp + got, sizeof(resp) - 1 - got, 0);
      if (r > 0) {
        got += (size_t)r;
        if (memmem(resp, got, "\r\n\r\n", 4) != NULL) break;
      } else if (r == 0) {
        break;
      } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
        break;
      }
    }
  }
  close(fd);
  resp[got] = '\0';
  return got >= 12 && strncmp(resp, "HTTP/", 5) == 0;
}

// ICMP echo via esp_ping (IDF 5.2: ping/ping_sock.h), non-blocking callbacks.
static void ping_end_cb(esp_ping_handle_t h, void *arg) {
  (void)h;
  SemaphoreHandle_t sem = (SemaphoreHandle_t)arg;
  if (sem != NULL) xSemaphoreGive(sem);
}

static bool ping_probe(const char *host, uint32_t timeout_ms) {
  ip_addr_t ip;
  if (!resolve_host(host, &ip, timeout_ms)) return false;

  static SemaphoreHandle_t sem = NULL;
  if (sem == NULL) sem = xSemaphoreCreateBinary();
  if (sem == NULL) return false;

  esp_ping_config_t cfg = {
      .count = 1,
      .interval_ms = 1000,
      .timeout_ms = timeout_ms,
      .data_size = 64,
      .tos = 0,
      .ttl = 64,
      .target_addr = ip,
      .task_stack_size = 3072,
      .task_prio = 2,
      .interface = 0,
  };
  esp_ping_callbacks_t cbs = {
      .on_ping_success = NULL,
      .on_ping_timeout = NULL,
      .on_ping_end = ping_end_cb,
      .cb_args = sem,
  };

  esp_ping_handle_t handle = NULL;
  if (esp_ping_new_session(&cfg, &cbs, &handle) != ESP_OK) return false;

  xSemaphoreTake(sem, 0);
  esp_err_t err = esp_ping_start(handle);
  if (err != ESP_OK) {
    esp_ping_delete_session(handle);
    return false;
  }
  bool done = xSemaphoreTake(sem, pdMS_TO_TICKS(timeout_ms + 1000)) == pdTRUE;
  uint32_t replies = 0;
  esp_ping_get_profile(handle, ESP_PING_PROF_REPLY, &replies, sizeof(replies));
  esp_ping_delete_session(handle);
  return done && replies > 0;
}

// ---------------------------------------------------------------------------
// ProbeRunner
// ---------------------------------------------------------------------------

void probe_runner_init(probe_runner_t *pr) {
  memset(&pr->cfg, 0, sizeof(pr->cfg));
  pr->lock = xSemaphoreCreateMutex();
  pr->result_queue = NULL;
  pr->allowed = false;
  pr->last_cycle_ms = 0;
}

void probe_runner_set_config(probe_runner_t *pr, const watchdog_config_t *cfg) {
  if (pr->lock != NULL) xSemaphoreTake(pr->lock, portMAX_DELAY);
  pr->cfg = *cfg;
  if (pr->lock != NULL) xSemaphoreGive(pr->lock);
}

void probe_runner_set_allowed(probe_runner_t *pr, bool allowed) { pr->allowed = allowed; }
void probe_runner_set_result_queue(probe_runner_t *pr, QueueHandle_t q) {
  pr->result_queue = q;
}

static bool run_cycle(probe_runner_t *pr, bool *all_ok) {
  watchdog_config_t cfg;
  if (pr->lock != NULL) xSemaphoreTake(pr->lock, portMAX_DELAY);
  cfg = pr->cfg;
  if (pr->lock != NULL) xSemaphoreGive(pr->lock);

  if (cfg.probe_count == 0) {
    *all_ok = true;
    return true;
  }
  uint8_t ok_count = 0;
  for (uint8_t i = 0; i < cfg.probe_count; i++) {
    const probe_config_t *p = &cfg.probes[i];
    bool ok = false;
    switch (p->type) {
      case PROBE_PING:
        ok = ping_probe(p->target, cfg.timeout_ms);
        break;
      case PROBE_TCP:
        ok = tcp_probe(p->target, p->port, cfg.timeout_ms);
        break;
      case PROBE_HTTP:
        ok = http_probe(p->target, p->port, p->url, cfg.timeout_ms);
        break;
      case PROBE_DNS: {
        ip_addr_t tmp;
        ok = dns_resolve(p->target, &tmp, cfg.timeout_ms);
        break;
      }
    }
    LOG_D("probe", "[%u/%u] %s %s:%u %s -> %s", (unsigned)(i + 1),
          (unsigned)cfg.probe_count, probe_type_to_str(p->type), p->target,
          (unsigned)p->port, p->url, ok ? "OK" : "FAIL");
    if (ok) ok_count++;
  }
  // mode all: trigger only when EVERY probe fails -> healthy if any succeeded.
  // mode any: trigger when ANY probe fails -> healthy only if all succeeded.
  *all_ok = cfg.mode_all ? (ok_count > 0) : (ok_count == cfg.probe_count);
  return true;
}

void probe_runner_task_loop(probe_runner_t *pr) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(100));
    uint32_t now = now_ms();
    if (!pr->allowed) {
      pr->last_cycle_ms = now;
      continue;
    }
    watchdog_config_t cfg;
    if (pr->lock != NULL) xSemaphoreTake(pr->lock, portMAX_DELAY);
    cfg = pr->cfg;
    if (pr->lock != NULL) xSemaphoreGive(pr->lock);
    if (now - pr->last_cycle_ms < cfg.interval_ms) continue;
    pr->last_cycle_ms = now;

    bool all_ok = true;
    run_cycle(pr, &all_ok);
    if (pr->result_queue != NULL) xQueueSend(pr->result_queue, &all_ok, pdMS_TO_TICKS(100));
  }
}
