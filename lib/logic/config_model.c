#include "config_model.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

const char *boot_policy_to_str(boot_policy_t p) {
  switch (p) {
    case BOOT_POLICY_RESTORE_LAST: return "restore_last";
    case BOOT_POLICY_ALWAYS_ON: return "always_on";
    case BOOT_POLICY_ALWAYS_OFF: return "always_off";
  }
  return "always_on";
}

bool boot_policy_from_str(const char *s, boot_policy_t *out) {
  if (s == NULL || out == NULL) return false;
  if (strcmp(s, "restore_last") == 0) { *out = BOOT_POLICY_RESTORE_LAST; return true; }
  if (strcmp(s, "always_on") == 0) { *out = BOOT_POLICY_ALWAYS_ON; return true; }
  if (strcmp(s, "always_off") == 0) { *out = BOOT_POLICY_ALWAYS_OFF; return true; }
  return false;
}

const char *probe_type_to_str(probe_type_t p) {
  switch (p) {
    case PROBE_PING: return "ping";
    case PROBE_TCP: return "tcp";
    case PROBE_HTTP: return "http";
    case PROBE_DNS: return "dns";
  }
  return "ping";
}

bool probe_type_from_str(const char *s, probe_type_t *out) {
  if (s == NULL || out == NULL) return false;
  if (strcmp(s, "ping") == 0) { *out = PROBE_PING; return true; }
  if (strcmp(s, "tcp") == 0 || strcmp(s, "tcp_connect") == 0) { *out = PROBE_TCP; return true; }
  if (strcmp(s, "http") == 0) { *out = PROBE_HTTP; return true; }
  if (strcmp(s, "dns") == 0) { *out = PROBE_DNS; return true; }
  return false;
}

void config_defaults(app_config_t *c) {
  memset(c, 0, sizeof(*c));
  strcpy(c->device_name, "network-watchdog");
  c->boot_policy = BOOT_POLICY_ALWAYS_ON;
  c->ap_channel = 1;
  c->ap_max_clients = 4;
  strcpy(c->http_user, "admin");

  // MQTT off by default until a broker is configured.
  c->mqtt.enabled = false;
  strcpy(c->mqtt.host, "");
  c->mqtt.port = 1883;
  strcpy(c->mqtt.username, "");
  strcpy(c->mqtt.password, "");
  strcpy(c->mqtt.topic, "plug");
  c->mqtt.tls = false;

  watchdog_config_t *w = &c->watchdog;
  w->enabled = false;
  w->mode_all = true;
  w->interval_ms = 10000;
  w->timeout_ms = 2000;
  w->failure_threshold = 6;
  w->success_threshold = 3;
  w->confirm_failures = 2;
  w->boot_grace_ms = 120000;
  w->power_off_ms = 10000;
  w->max_reboots = 3;
  w->window_ms = 3600000;
  w->probe_count = 1;
  w->probes[0].type = PROBE_PING;
  strcpy(w->probes[0].target, "192.168.1.1");
  strcpy(w->probes[0].url, "/");

  c->config_version = CONFIG_VERSION;
}

static bool len_in_range(const char *s, size_t min_len, size_t max_len) {
  if (s == NULL) return false;
  size_t n = strnlen(s, max_len + 1);
  return n >= min_len && n <= max_len;
}

static bool set_error(char *err, size_t err_len, const char *message) {
  if (err != NULL && err_len > 0) snprintf(err, err_len, "%s", message);
  return false;
}

bool config_validate(const app_config_t *c, char *err, size_t err_len) {
  if (c == NULL) return set_error(err, err_len, "config is null");
  if (c->config_version != CONFIG_VERSION)
    return set_error(err, err_len, "unsupported config_version");
  if (c->boot_policy < BOOT_POLICY_RESTORE_LAST || c->boot_policy > BOOT_POLICY_ALWAYS_OFF)
    return set_error(err, err_len, "invalid boot_policy");
  if (!len_in_range(c->device_name, 1, 39))
    return set_error(err, err_len, "device_name must be 1..39 chars");
  if (!len_in_range(c->ap_ssid, 0, 32))
    return set_error(err, err_len, "ap_ssid too long");
  if (!len_in_range(c->ap_password, 0, 63))
    return set_error(err, err_len, "ap_password too long");
  size_t ap_pass_len = strnlen(c->ap_password, 64);
  if (ap_pass_len > 0 && ap_pass_len < 8)
    return set_error(err, err_len, "ap_password must be >= 8 chars or empty");
  if (c->ap_channel < 1 || c->ap_channel > 13)
    return set_error(err, err_len, "ap_channel must be 1..13");
  if (c->ap_max_clients < 1 || c->ap_max_clients > 8)
    return set_error(err, err_len, "ap_max_clients must be 1..8");
  if (!len_in_range(c->wifi_ssid, 0, 32))
    return set_error(err, err_len, "wifi_ssid too long");
  if (!len_in_range(c->wifi_password, 0, 63))
    return set_error(err, err_len, "wifi_password too long");
  size_t wifi_pass_len = strnlen(c->wifi_password, 64);
  if (c->wifi_enabled && c->wifi_ssid[0] == '\0')
    return set_error(err, err_len, "wifi_ssid required when wifi enabled");
  if (c->wifi_enabled && wifi_pass_len > 0 && wifi_pass_len < 8)
    return set_error(err, err_len, "wifi_password must be 8..63 chars or empty");
  if (!len_in_range(c->http_user, 1, 31))
    return set_error(err, err_len, "http_user must be 1..31 chars");
  if (!len_in_range(c->http_password, 0, 63))
    return set_error(err, err_len, "http_password too long");
  if (c->http_password[0] != '\0' && strnlen(c->http_password, 64) < 8)
    return set_error(err, err_len, "http_password must be >= 8 chars or empty");

  const mqtt_config_t *m = &c->mqtt;
  if (!len_in_range(m->topic, 1, 95))
    return set_error(err, err_len, "mqtt.topic must be 1..95 chars");
  if (m->host[0] != '\0' && !len_in_range(m->host, 1, 127))
    return set_error(err, err_len, "mqtt.host too long");
  if (!len_in_range(m->username, 0, 63))
    return set_error(err, err_len, "mqtt.username too long");
  if (!len_in_range(m->password, 0, 63))
    return set_error(err, err_len, "mqtt.password too long");
  if (m->enabled && m->host[0] == '\0')
    return set_error(err, err_len, "mqtt.host required when mqtt enabled");
  if (m->tls && m->port != 8883)
    return set_error(err, err_len, "mqtt.port must be 8883 when tls enabled");

  const watchdog_config_t *w = &c->watchdog;
  if (w->interval_ms < 1000 || w->interval_ms > 3600000)
    return set_error(err, err_len, "watchdog.interval_ms must be 1000..3600000");
  if (w->timeout_ms < 100 || w->timeout_ms > 60000)
    return set_error(err, err_len, "watchdog.timeout_ms must be 100..60000");
  if (w->timeout_ms > w->interval_ms)
    return set_error(err, err_len, "watchdog.timeout_ms must not exceed interval_ms");
  if (w->failure_threshold < 1 || w->failure_threshold > 100)
    return set_error(err, err_len, "watchdog.failure_threshold must be 1..100");
  if (w->success_threshold < 1 || w->success_threshold > 100)
    return set_error(err, err_len, "watchdog.success_threshold must be 1..100");
  if (w->confirm_failures > 20)
    return set_error(err, err_len, "watchdog.confirm_failures must be 0..20");
  if (w->boot_grace_ms < 1000 || w->boot_grace_ms > 3600000)
    return set_error(err, err_len, "watchdog.boot_grace_ms must be 1000..3600000");
  if (w->power_off_ms < 500 || w->power_off_ms > 120000)
    return set_error(err, err_len, "watchdog.power_off_ms must be 500..120000");
  if (w->max_reboots < 1 || w->max_reboots > 16)
    return set_error(err, err_len, "watchdog.max_reboots must be 1..16");
  if (w->window_ms < 60000 || w->window_ms > 604800000)
    return set_error(err, err_len, "watchdog.window_ms must be 60000..604800000");
  if (w->probe_count > MAX_PROBES)
    return set_error(err, err_len, "watchdog has too many probes");
  if (w->enabled && w->probe_count < 1)
    return set_error(err, err_len, "watchdog requires 1..8 probes");

  for (uint8_t i = 0; i < w->probe_count; i++) {
    const probe_config_t *p = &w->probes[i];
    if (p->type < PROBE_PING || p->type > PROBE_DNS)
      return set_error(err, err_len, "invalid probe type");
    if (!len_in_range(p->target, 1, 63))
      return set_error(err, err_len, "probe target must be 1..63 chars");
    if ((p->type == PROBE_TCP || p->type == PROBE_HTTP) && p->port == 0)
      return set_error(err, err_len, "probe port required for tcp/http");
    if (p->type == PROBE_HTTP) {
      if (!len_in_range(p->url, 1, 159))
        return set_error(err, err_len, "probe url must be 1..159 chars");
      if (p->url[0] != '/')
        return set_error(err, err_len, "probe url must start with '/'");
    }
  }
  return true;
}
