#include <unity.h>

#include <string.h>

#include "config_json.h"
#include "config_model.h"

static void test_roundtrip(void) {
  app_config_t c;
  config_defaults(&c);
  strcpy(c.device_name, "hall-router");
  c.boot_policy = BOOT_POLICY_RESTORE_LAST;
  c.wifi_enabled = true;
  strcpy(c.wifi_ssid, "HomeNet");
  strcpy(c.wifi_password, "s3cret");
  c.ap_channel = 6;
  c.ap_max_clients = 2;
  c.watchdog.enabled = true;
  c.watchdog.mode_all = false;
  c.watchdog.probe_count = 3;
  c.watchdog.probes[0].type = PROBE_PING;
  strcpy(c.watchdog.probes[0].target, "192.168.1.1");
  c.watchdog.probes[1].type = PROBE_HTTP;
  strcpy(c.watchdog.probes[1].target, "192.168.1.1");
  strcpy(c.watchdog.probes[1].url, "/status");
  c.watchdog.probes[1].port = 8080;
  c.watchdog.probes[2].type = PROBE_DNS;
  strcpy(c.watchdog.probes[2].target, "one.one.one.one");

  cJSON *root = config_to_json(&c);
  TEST_ASSERT_NOT_NULL(root);
  char *s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  TEST_ASSERT_NOT_NULL(s);
  TEST_ASSERT_TRUE(strlen(s) > 50);

  cJSON *doc = cJSON_Parse(s);
  cJSON_free(s);
  TEST_ASSERT_NOT_NULL(doc);

  app_config_t c2;
  config_defaults(&c2);
  char err[64];
  TEST_ASSERT_TRUE(config_from_json(doc, &c2, err, sizeof(err)));
  cJSON_Delete(doc);

  TEST_ASSERT_EQUAL_STRING("hall-router", c2.device_name);
  TEST_ASSERT_EQUAL_INT(BOOT_POLICY_RESTORE_LAST, (int)c2.boot_policy);
  TEST_ASSERT_TRUE(c2.wifi_enabled);
  TEST_ASSERT_EQUAL_STRING("HomeNet", c2.wifi_ssid);
  TEST_ASSERT_EQUAL_STRING("s3cret", c2.wifi_password);
  TEST_ASSERT_EQUAL_INT(6, c2.ap_channel);
  TEST_ASSERT_EQUAL_INT(2, c2.ap_max_clients);
  TEST_ASSERT_TRUE(c2.watchdog.enabled);
  TEST_ASSERT_FALSE(c2.watchdog.mode_all);
  TEST_ASSERT_EQUAL_INT(3, c2.watchdog.probe_count);
  TEST_ASSERT_EQUAL_INT(PROBE_HTTP, (int)c2.watchdog.probes[1].type);
  TEST_ASSERT_EQUAL_STRING("/status", c2.watchdog.probes[1].url);
  TEST_ASSERT_EQUAL_INT(8080, c2.watchdog.probes[1].port);
  TEST_ASSERT_EQUAL_INT(PROBE_DNS, (int)c2.watchdog.probes[2].type);
}

static void test_overlay_keeps_missing(void) {
  app_config_t c;
  config_defaults(&c);
  strcpy(c.device_name, "keep-me");

  cJSON *obj = cJSON_CreateObject();
  cJSON_AddStringToObject(obj, "device_name", "new-name");
  // no watchdog key at all -> watchdog untouched
  char err[64];
  TEST_ASSERT_TRUE(config_from_json(obj, &c, err, sizeof(err)));
  cJSON_Delete(obj);
  TEST_ASSERT_EQUAL_STRING("new-name", c.device_name);
  TEST_ASSERT_FALSE(c.watchdog.enabled);
}

static void test_watchdog_partial_overlay(void) {
  watchdog_config_t w;
  memset(&w, 0, sizeof(w));
  w.enabled = false;
  w.interval_ms = 10000;
  w.timeout_ms = 2000;
  w.failure_threshold = 6;
  w.probe_count = 1;

  cJSON *obj = cJSON_CreateObject();
  cJSON_AddBoolToObject(obj, "enabled", true);
  cJSON_AddNumberToObject(obj, "interval_ms", 15000);

  char err[64];
  TEST_ASSERT_TRUE(watchdog_from_json(obj, &w, err, sizeof(err)));
  cJSON_Delete(obj);
  TEST_ASSERT_TRUE(w.enabled);
  TEST_ASSERT_EQUAL_INT(15000, w.interval_ms);
  TEST_ASSERT_EQUAL_INT(2000, w.timeout_ms);  // untouched field keeps value
  TEST_ASSERT_EQUAL_INT(6, w.failure_threshold);

  // out of range must fail
  cJSON *bad = cJSON_CreateObject();
  cJSON_AddNumberToObject(bad, "interval_ms", 50);
  TEST_ASSERT_FALSE(watchdog_from_json(bad, &w, err, sizeof(err)));
  cJSON_Delete(bad);
}

static void test_invalid_mode_rejected(void) {
  watchdog_config_t w;
  memset(&w, 0, sizeof(w));
  cJSON *obj = cJSON_CreateObject();
  cJSON_AddStringToObject(obj, "mode", "sometimes");
  char err[64];
  TEST_ASSERT_FALSE(watchdog_from_json(obj, &w, err, sizeof(err)));
  cJSON_Delete(obj);
}

static void test_probes_replaced_when_present(void) {
  watchdog_config_t w;
  memset(&w, 0, sizeof(w));
  w.probe_count = 3;  // would be replaced

  cJSON *obj = cJSON_CreateObject();
  cJSON *arr = cJSON_AddArrayToObject(obj, "probes");
  cJSON *p1 = cJSON_CreateObject();
  cJSON_AddStringToObject(p1, "type", "tcp");
  cJSON_AddStringToObject(p1, "target", "192.168.1.1");
  cJSON_AddNumberToObject(p1, "port", 443);
  cJSON_AddItemToArray(arr, p1);
  cJSON *p2 = cJSON_CreateObject();
  cJSON_AddStringToObject(p2, "type", "dns");
  cJSON_AddStringToObject(p2, "target", "example.com");
  cJSON_AddItemToArray(arr, p2);

  char err[64];
  TEST_ASSERT_TRUE(watchdog_from_json(obj, &w, err, sizeof(err)));
  cJSON_Delete(obj);
  TEST_ASSERT_EQUAL_INT(2, w.probe_count);
  TEST_ASSERT_EQUAL_INT(PROBE_TCP, (int)w.probes[0].type);
  TEST_ASSERT_EQUAL_INT(443, w.probes[0].port);
  TEST_ASSERT_EQUAL_INT(PROBE_DNS, (int)w.probes[1].type);
}

static void test_invalid_probe_type_rejected(void) {
  watchdog_config_t w;
  memset(&w, 0, sizeof(w));
  cJSON *obj = cJSON_CreateObject();
  cJSON *arr = cJSON_AddArrayToObject(obj, "probes");
  cJSON *p = cJSON_CreateObject();
  cJSON_AddStringToObject(p, "type", "quantum");
  cJSON_AddItemToArray(arr, p);
  char err[64];
  TEST_ASSERT_FALSE(watchdog_from_json(obj, &w, err, sizeof(err)));
  cJSON_Delete(obj);
}

static void test_failed_overlay_is_atomic(void) {
  app_config_t c;
  config_defaults(&c);
  strcpy(c.device_name, "original");
  cJSON *obj = cJSON_CreateObject();
  cJSON_AddStringToObject(obj, "device_name", "changed");
  cJSON *wd = cJSON_AddObjectToObject(obj, "watchdog");
  cJSON_AddNumberToObject(wd, "interval_ms", 50);
  char err[96];
  TEST_ASSERT_FALSE(config_from_json(obj, &c, err, sizeof(err)));
  TEST_ASSERT_EQUAL_STRING("original", c.device_name);
  TEST_ASSERT_EQUAL_INT(10000, c.watchdog.interval_ms);
  cJSON_Delete(obj);
}

static void test_public_config_contains_no_passwords(void) {
  app_config_t c;
  config_defaults(&c);
  strcpy(c.wifi_password, "wifi-secret");
  strcpy(c.ap_password, "ap-secret");
  strcpy(c.http_password, "http-secret");
  cJSON *obj = config_to_public_json(&c);
  TEST_ASSERT_NOT_NULL(obj);
  char *s = cJSON_PrintUnformatted(obj);
  TEST_ASSERT_NOT_NULL(s);
  TEST_ASSERT_NULL(strstr(s, "wifi-secret"));
  TEST_ASSERT_NULL(strstr(s, "ap-secret"));
  TEST_ASSERT_NULL(strstr(s, "http-secret"));
  TEST_ASSERT_NOT_NULL(strstr(s, "password_configured"));
  cJSON_free(s);
  cJSON_Delete(obj);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_roundtrip);
  RUN_TEST(test_overlay_keeps_missing);
  RUN_TEST(test_watchdog_partial_overlay);
  RUN_TEST(test_invalid_mode_rejected);
  RUN_TEST(test_probes_replaced_when_present);
  RUN_TEST(test_invalid_probe_type_rejected);
  RUN_TEST(test_failed_overlay_is_atomic);
  RUN_TEST(test_public_config_contains_no_passwords);
  return UNITY_END();
}
