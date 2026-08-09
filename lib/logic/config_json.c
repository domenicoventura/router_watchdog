#include "config_json.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

static bool fail(char *err, size_t err_len, const char *fmt, const char *field) {
  if (err != NULL && err_len > 0) snprintf(err, err_len, fmt, field);
  return false;
}

static bool has_only_known_keys(const cJSON *obj, const char *const *keys, size_t key_count,
                                char *err, size_t err_len, const char *prefix) {
  if (obj == NULL || !cJSON_IsObject(obj)) return fail(err, err_len, "%s must be an object", prefix);
  const cJSON *it = NULL;
  cJSON_ArrayForEach(it, obj) {
    bool known = false;
    for (size_t i = 0; i < key_count; i++) {
      if (strcmp(it->string, keys[i]) == 0) {
        known = true;
        break;
      }
    }
    if (!known) {
      if (err != NULL && err_len > 0) snprintf(err, err_len, "unknown field %s.%s", prefix, it->string);
      return false;
    }
  }
  return true;
}

static bool json_get_str(const cJSON *obj, const char *key, char *dst, size_t cap,
                         char *err, size_t err_len, const char *field) {
  const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (it == NULL) return true;
  if (!cJSON_IsString(it) || it->valuestring == NULL)
    return fail(err, err_len, "field %s must be a string", field);
  size_t n = strlen(it->valuestring);
  if (n >= cap) return fail(err, err_len, "field %s is too long", field);
  memcpy(dst, it->valuestring, n + 1);
  return true;
}

static bool json_get_bool(const cJSON *obj, const char *key, bool *dst,
                          char *err, size_t err_len, const char *field) {
  const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (it == NULL) return true;
  if (!cJSON_IsBool(it)) return fail(err, err_len, "field %s must be a boolean", field);
  *dst = cJSON_IsTrue(it);
  return true;
}

static bool json_get_u32(const cJSON *obj, const char *key, uint32_t *dst, uint32_t lo,
                         uint32_t hi, char *err, size_t err_len, const char *field) {
  const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (it == NULL) return true;
  double value = it->valuedouble;
  if (!cJSON_IsNumber(it) || value != value || value < (double)lo ||
      value > (double)hi || (double)(uint32_t)value != value)
    return fail(err, err_len, "field %s must be an integer in range", field);
  *dst = (uint32_t)it->valuedouble;
  return true;
}

static bool json_get_u16(const cJSON *obj, const char *key, uint16_t *dst, uint32_t lo,
                         uint32_t hi, char *err, size_t err_len, const char *field) {
  uint32_t value = 0;
  if (!json_get_u32(obj, key, &value, lo, hi, err, err_len, field)) return false;
  if (cJSON_GetObjectItemCaseSensitive(obj, key) != NULL) *dst = (uint16_t)value;
  return true;
}

static bool json_get_u8(const cJSON *obj, const char *key, uint8_t *dst, uint32_t lo,
                        uint32_t hi, char *err, size_t err_len, const char *field) {
  uint32_t value = 0;
  if (!json_get_u32(obj, key, &value, lo, hi, err, err_len, field)) return false;
  if (cJSON_GetObjectItemCaseSensitive(obj, key) != NULL) *dst = (uint8_t)value;
  return true;
}

static bool json_get_object(const cJSON *obj, const char *key, const cJSON **out,
                            char *err, size_t err_len, const char *field) {
  const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (it == NULL) {
    *out = NULL;
    return true;
  }
  if (!cJSON_IsObject(it)) return fail(err, err_len, "field %s must be an object", field);
  *out = it;
  return true;
}

static bool json_get_array(const cJSON *obj, const char *key, const cJSON **out,
                           char *err, size_t err_len, const char *field) {
  const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (it == NULL) {
    *out = NULL;
    return true;
  }
  if (!cJSON_IsArray(it)) return fail(err, err_len, "field %s must be an array", field);
  *out = it;
  return true;
}

static bool parse_probe(const cJSON *in, probe_config_t *p, uint8_t index,
                        char *err, size_t err_len) {
  char prefix[32];
  snprintf(prefix, sizeof(prefix), "watchdog.probes[%u]", (unsigned)index);
  const char *const keys[] = {"type", "target", "port", "url"};
  if (!has_only_known_keys(in, keys, sizeof(keys) / sizeof(keys[0]), err, err_len, prefix)) return false;

  const cJSON *type = cJSON_GetObjectItemCaseSensitive(in, "type");
  if (type != NULL) {
    if (!cJSON_IsString(type) || type->valuestring == NULL)
      return fail(err, err_len, "field %s.type must be a string", prefix);
    if (!probe_type_from_str(type->valuestring, &p->type)) {
      if (err != NULL && err_len > 0)
        snprintf(err, err_len, "invalid probe type '%s'", type->valuestring);
      return false;
    }
  }
  if (!json_get_str(in, "target", p->target, sizeof(p->target), err, err_len, "probe.target"))
    return false;
  if (!json_get_u16(in, "port", &p->port, 0, 65535, err, err_len, "probe.port")) return false;
  if (!json_get_str(in, "url", p->url, sizeof(p->url), err, err_len, "probe.url")) return false;
  return true;
}

cJSON *watchdog_to_json(const watchdog_config_t *w) {
  if (w == NULL) return NULL;
  cJSON *obj = cJSON_CreateObject();
  if (obj == NULL) return NULL;
  cJSON_AddBoolToObject(obj, "enabled", w->enabled);
  cJSON_AddStringToObject(obj, "mode", w->mode_all ? "all" : "any");
  cJSON_AddNumberToObject(obj, "interval_ms", w->interval_ms);
  cJSON_AddNumberToObject(obj, "timeout_ms", w->timeout_ms);
  cJSON_AddNumberToObject(obj, "failure_threshold", w->failure_threshold);
  cJSON_AddNumberToObject(obj, "success_threshold", w->success_threshold);
  cJSON_AddNumberToObject(obj, "confirm_failures", w->confirm_failures);
  cJSON_AddNumberToObject(obj, "boot_grace_ms", w->boot_grace_ms);
  cJSON_AddNumberToObject(obj, "power_off_ms", w->power_off_ms);
  cJSON_AddNumberToObject(obj, "max_reboots", w->max_reboots);
  cJSON_AddNumberToObject(obj, "window_ms", w->window_ms);
  cJSON *arr = cJSON_AddArrayToObject(obj, "probes");
  if (arr == NULL) {
    cJSON_Delete(obj);
    return NULL;
  }
  for (uint8_t i = 0; i < w->probe_count && i < MAX_PROBES; i++) {
    const probe_config_t *p = &w->probes[i];
    cJSON *po = cJSON_CreateObject();
    if (po == NULL) {
      cJSON_Delete(obj);
      return NULL;
    }
    cJSON_AddStringToObject(po, "type", probe_type_to_str(p->type));
    cJSON_AddStringToObject(po, "target", p->target);
    cJSON_AddNumberToObject(po, "port", p->port);
    cJSON_AddStringToObject(po, "url", p->url);
    cJSON_AddItemToArray(arr, po);
  }
  return obj;
}

cJSON *config_to_json(const app_config_t *c) {
  if (c == NULL) return NULL;
  cJSON *obj = cJSON_CreateObject();
  if (obj == NULL) return NULL;
  cJSON_AddStringToObject(obj, "device_name", c->device_name);
  cJSON_AddNumberToObject(obj, "config_version", c->config_version);
  cJSON_AddStringToObject(obj, "boot_policy", boot_policy_to_str(c->boot_policy));

  cJSON *wifi = cJSON_AddObjectToObject(obj, "wifi");
  cJSON_AddBoolToObject(wifi, "enabled", c->wifi_enabled);
  cJSON_AddStringToObject(wifi, "ssid", c->wifi_ssid);
  cJSON_AddStringToObject(wifi, "password", c->wifi_password);

  cJSON *ap = cJSON_AddObjectToObject(obj, "ap");
  cJSON_AddStringToObject(ap, "ssid", c->ap_ssid);
  cJSON_AddStringToObject(ap, "password", c->ap_password);
  cJSON_AddNumberToObject(ap, "channel", c->ap_channel);
  cJSON_AddNumberToObject(ap, "max_clients", c->ap_max_clients);

  cJSON *auth = cJSON_AddObjectToObject(obj, "http_auth");
  cJSON_AddStringToObject(auth, "user", c->http_user);
  cJSON_AddStringToObject(auth, "password", c->http_password);

  cJSON *mq = cJSON_AddObjectToObject(obj, "mqtt");
  cJSON_AddBoolToObject(mq, "enabled", c->mqtt.enabled);
  cJSON_AddStringToObject(mq, "host", c->mqtt.host);
  cJSON_AddNumberToObject(mq, "port", c->mqtt.port);
  cJSON_AddStringToObject(mq, "username", c->mqtt.username);
  cJSON_AddStringToObject(mq, "password", c->mqtt.password);
  cJSON_AddStringToObject(mq, "topic", c->mqtt.topic);
  cJSON_AddBoolToObject(mq, "tls", c->mqtt.tls);

  cJSON *wd = watchdog_to_json(&c->watchdog);
  if (wd == NULL) {
    cJSON_Delete(obj);
    return NULL;
  }
  cJSON_AddItemToObject(obj, "watchdog", wd);
  return obj;
}

cJSON *config_to_public_json(const app_config_t *c) {
  if (c == NULL) return NULL;
  cJSON *obj = cJSON_CreateObject();
  if (obj == NULL) return NULL;
  cJSON_AddStringToObject(obj, "device_name", c->device_name);
  cJSON_AddNumberToObject(obj, "config_version", c->config_version);
  cJSON_AddStringToObject(obj, "boot_policy", boot_policy_to_str(c->boot_policy));

  cJSON *wifi = cJSON_AddObjectToObject(obj, "wifi");
  cJSON_AddBoolToObject(wifi, "enabled", c->wifi_enabled);
  cJSON_AddStringToObject(wifi, "ssid", c->wifi_ssid);
  cJSON_AddBoolToObject(wifi, "password_configured", c->wifi_password[0] != '\0');

  cJSON *ap = cJSON_AddObjectToObject(obj, "ap");
  cJSON_AddStringToObject(ap, "ssid", c->ap_ssid);
  cJSON_AddBoolToObject(ap, "password_configured", true);
  cJSON_AddStringToObject(ap, "password_mode", c->ap_password[0] == '\0' ? "derived" : "custom");
  cJSON_AddNumberToObject(ap, "channel", c->ap_channel);
  cJSON_AddNumberToObject(ap, "max_clients", c->ap_max_clients);

  cJSON *auth = cJSON_AddObjectToObject(obj, "http_auth");
  cJSON_AddStringToObject(auth, "user", c->http_user);
  cJSON_AddBoolToObject(auth, "password_configured", true);
  cJSON_AddStringToObject(auth, "password_mode", c->http_password[0] == '\0' ? "derived" : "custom");

  cJSON *mq = cJSON_AddObjectToObject(obj, "mqtt");
  cJSON_AddBoolToObject(mq, "enabled", c->mqtt.enabled);
  cJSON_AddStringToObject(mq, "host", c->mqtt.host);
  cJSON_AddNumberToObject(mq, "port", c->mqtt.port);
  cJSON_AddBoolToObject(mq, "username_configured", c->mqtt.username[0] != '\0');
  cJSON_AddStringToObject(mq, "topic", c->mqtt.topic);
  cJSON_AddBoolToObject(mq, "tls", c->mqtt.tls);

  cJSON *wd = watchdog_to_json(&c->watchdog);
  if (wd == NULL) {
    cJSON_Delete(obj);
    return NULL;
  }
  cJSON_AddItemToObject(obj, "watchdog", wd);
  return obj;
}

static bool watchdog_from_json_inplace(const cJSON *in, watchdog_config_t *w, char *err, size_t err_len) {
  if (in == NULL || w == NULL) return fail(err, err_len, "%s is invalid", "watchdog");
  const char *const keys[] = {"enabled", "mode", "interval_ms", "timeout_ms",
                              "failure_threshold", "success_threshold", "confirm_failures",
                              "boot_grace_ms", "power_off_ms", "max_reboots", "window_ms", "probes"};
  if (!has_only_known_keys(in, keys, sizeof(keys) / sizeof(keys[0]), err, err_len, "watchdog")) return false;

  if (!json_get_bool(in, "enabled", &w->enabled, err, err_len, "watchdog.enabled")) return false;
  const cJSON *mode = cJSON_GetObjectItemCaseSensitive(in, "mode");
  if (mode != NULL) {
    if (!cJSON_IsString(mode) || mode->valuestring == NULL)
      return fail(err, err_len, "field %s must be a string", "watchdog.mode");
    if (strcmp(mode->valuestring, "all") == 0) w->mode_all = true;
    else if (strcmp(mode->valuestring, "any") == 0) w->mode_all = false;
    else return fail(err, err_len, "field %s has an invalid value", "watchdog.mode");
  }
  if (!json_get_u32(in, "interval_ms", &w->interval_ms, 1000, 3600000, err, err_len, "watchdog.interval_ms")) return false;
  if (!json_get_u32(in, "timeout_ms", &w->timeout_ms, 100, 60000, err, err_len, "watchdog.timeout_ms")) return false;
  if (!json_get_u16(in, "failure_threshold", &w->failure_threshold, 1, 100, err, err_len, "watchdog.failure_threshold")) return false;
  if (!json_get_u16(in, "success_threshold", &w->success_threshold, 1, 100, err, err_len, "watchdog.success_threshold")) return false;
  if (!json_get_u16(in, "confirm_failures", &w->confirm_failures, 0, 20, err, err_len, "watchdog.confirm_failures")) return false;
  if (!json_get_u32(in, "boot_grace_ms", &w->boot_grace_ms, 1000, 3600000, err, err_len, "watchdog.boot_grace_ms")) return false;
  if (!json_get_u32(in, "power_off_ms", &w->power_off_ms, 500, 120000, err, err_len, "watchdog.power_off_ms")) return false;
  if (!json_get_u16(in, "max_reboots", &w->max_reboots, 1, 16, err, err_len, "watchdog.max_reboots")) return false;
  if (!json_get_u32(in, "window_ms", &w->window_ms, 60000, 604800000, err, err_len, "watchdog.window_ms")) return false;

  const cJSON *arr = NULL;
  if (!json_get_array(in, "probes", &arr, err, err_len, "watchdog.probes")) return false;
  if (arr != NULL) {
    int count = cJSON_GetArraySize(arr);
    if (count < 0 || count > (int)MAX_PROBES)
      return fail(err, err_len, "field %s has too many items", "watchdog.probes");
    probe_config_t parsed[MAX_PROBES];
    memset(parsed, 0, sizeof(parsed));
    for (int i = 0; i < count; i++) {
      const cJSON *item = cJSON_GetArrayItem(arr, i);
      if (item == NULL || !cJSON_IsObject(item))
        return fail(err, err_len, "field %s contains a non-object", "watchdog.probes");
      if (!parse_probe(item, &parsed[i], (uint8_t)i, err, err_len)) return false;
    }
    memcpy(w->probes, parsed, sizeof(parsed));
    w->probe_count = (uint8_t)count;
  }
  return true;
}

bool watchdog_from_json(const cJSON *in, watchdog_config_t *w, char *err, size_t err_len) {
  if (w == NULL) return fail(err, err_len, "%s is invalid", "watchdog");
  watchdog_config_t candidate = *w;
  if (!watchdog_from_json_inplace(in, &candidate, err, err_len)) return false;
  *w = candidate;
  return true;
}

static bool config_from_json_inplace(const cJSON *in, app_config_t *c, char *err, size_t err_len) {
  if (in == NULL || c == NULL) return fail(err, err_len, "%s is invalid", "config");
  const char *const keys[] = {"device_name", "config_version", "boot_policy", "wifi", "ap", "http_auth", "mqtt", "watchdog"};
  if (!has_only_known_keys(in, keys, sizeof(keys) / sizeof(keys[0]), err, err_len, "config")) return false;

  if (!json_get_str(in, "device_name", c->device_name, sizeof(c->device_name), err, err_len, "device_name")) return false;
  const cJSON *policy = cJSON_GetObjectItemCaseSensitive(in, "boot_policy");
  if (policy != NULL) {
    if (!cJSON_IsString(policy) || policy->valuestring == NULL)
      return fail(err, err_len, "field %s must be a string", "boot_policy");
    if (!boot_policy_from_str(policy->valuestring, &c->boot_policy))
      return fail(err, err_len, "field %s has an invalid value", "boot_policy");
  }
  if (!json_get_u32(in, "config_version", &c->config_version, CONFIG_VERSION, CONFIG_VERSION,
                    err, err_len, "config_version")) return false;

  const cJSON *wifi = NULL;
  if (!json_get_object(in, "wifi", &wifi, err, err_len, "wifi")) return false;
  if (wifi != NULL) {
    const char *const wifi_keys[] = {"enabled", "ssid", "password"};
    if (!has_only_known_keys(wifi, wifi_keys, sizeof(wifi_keys) / sizeof(wifi_keys[0]), err, err_len, "wifi")) return false;
    if (!json_get_bool(wifi, "enabled", &c->wifi_enabled, err, err_len, "wifi.enabled")) return false;
    if (!json_get_str(wifi, "ssid", c->wifi_ssid, sizeof(c->wifi_ssid), err, err_len, "wifi.ssid")) return false;
    if (!json_get_str(wifi, "password", c->wifi_password, sizeof(c->wifi_password), err, err_len, "wifi.password")) return false;
  }

  const cJSON *ap = NULL;
  if (!json_get_object(in, "ap", &ap, err, err_len, "ap")) return false;
  if (ap != NULL) {
    const char *const ap_keys[] = {"ssid", "password", "channel", "max_clients"};
    if (!has_only_known_keys(ap, ap_keys, sizeof(ap_keys) / sizeof(ap_keys[0]), err, err_len, "ap")) return false;
    if (!json_get_str(ap, "ssid", c->ap_ssid, sizeof(c->ap_ssid), err, err_len, "ap.ssid")) return false;
    if (!json_get_str(ap, "password", c->ap_password, sizeof(c->ap_password), err, err_len, "ap.password")) return false;
    if (!json_get_u8(ap, "channel", &c->ap_channel, 1, 13, err, err_len, "ap.channel")) return false;
    if (!json_get_u8(ap, "max_clients", &c->ap_max_clients, 1, 8, err, err_len, "ap.max_clients")) return false;
  }

  const cJSON *auth = NULL;
  if (!json_get_object(in, "http_auth", &auth, err, err_len, "http_auth")) return false;
  if (auth != NULL) {
    const char *const auth_keys[] = {"user", "password"};
    if (!has_only_known_keys(auth, auth_keys, sizeof(auth_keys) / sizeof(auth_keys[0]), err, err_len, "http_auth")) return false;
    if (!json_get_str(auth, "user", c->http_user, sizeof(c->http_user), err, err_len, "http_auth.user")) return false;
    if (!json_get_str(auth, "password", c->http_password, sizeof(c->http_password), err, err_len, "http_auth.password")) return false;
  }

  const cJSON *mq = NULL;
  if (!json_get_object(in, "mqtt", &mq, err, err_len, "mqtt")) return false;
  if (mq != NULL) {
    const char *const mq_keys[] = {"enabled", "host", "port", "username", "password", "topic", "tls"};
    if (!has_only_known_keys(mq, mq_keys, sizeof(mq_keys) / sizeof(mq_keys[0]), err, err_len, "mqtt")) return false;
    if (!json_get_bool(mq, "enabled", &c->mqtt.enabled, err, err_len, "mqtt.enabled")) return false;
    if (!json_get_str(mq, "host", c->mqtt.host, sizeof(c->mqtt.host), err, err_len, "mqtt.host")) return false;
    if (!json_get_u16(mq, "port", &c->mqtt.port, 1, 65535, err, err_len, "mqtt.port")) return false;
    if (!json_get_str(mq, "username", c->mqtt.username, sizeof(c->mqtt.username), err, err_len, "mqtt.username")) return false;
    if (!json_get_str(mq, "password", c->mqtt.password, sizeof(c->mqtt.password), err, err_len, "mqtt.password")) return false;
    if (!json_get_str(mq, "topic", c->mqtt.topic, sizeof(c->mqtt.topic), err, err_len, "mqtt.topic")) return false;
    if (!json_get_bool(mq, "tls", &c->mqtt.tls, err, err_len, "mqtt.tls")) return false;
  }

  const cJSON *wd = NULL;
  if (!json_get_object(in, "watchdog", &wd, err, err_len, "watchdog")) return false;
  if (wd != NULL && !watchdog_from_json_inplace(wd, &c->watchdog, err, err_len)) return false;
  return true;
}

bool config_from_json(const cJSON *in, app_config_t *c, char *err, size_t err_len) {
  if (c == NULL) return fail(err, err_len, "%s is invalid", "config");
  app_config_t candidate = *c;
  if (!config_from_json_inplace(in, &candidate, err, err_len)) return false;
  *c = candidate;
  return true;
}
