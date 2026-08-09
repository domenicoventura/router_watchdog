#include <unity.h>

#include <string.h>

#include "config_model.h"

static void test_defaults(void) {
  app_config_t c;
  config_defaults(&c);
  TEST_ASSERT_EQUAL_STRING("network-watchdog", c.device_name);
  TEST_ASSERT_EQUAL_INT(BOOT_POLICY_ALWAYS_ON, (int)c.boot_policy);
  TEST_ASSERT_FALSE(c.watchdog.enabled);  // watchdog disabled by default
  TEST_ASSERT_EQUAL_INT(10000, c.watchdog.interval_ms);
  TEST_ASSERT_EQUAL_INT(2000, c.watchdog.timeout_ms);
  TEST_ASSERT_EQUAL_INT(6, c.watchdog.failure_threshold);
  TEST_ASSERT_EQUAL_INT(3, c.watchdog.success_threshold);
  TEST_ASSERT_EQUAL_INT(120000, c.watchdog.boot_grace_ms);
  TEST_ASSERT_EQUAL_INT(10000, c.watchdog.power_off_ms);
  TEST_ASSERT_EQUAL_INT(3, c.watchdog.max_reboots);
  TEST_ASSERT_EQUAL_INT(3600000, c.watchdog.window_ms);
  TEST_ASSERT_EQUAL_INT(1, c.watchdog.probe_count);
  TEST_ASSERT_EQUAL_INT(CONFIG_VERSION, c.config_version);

  char err[64];
  TEST_ASSERT_TRUE(config_validate(&c, err, sizeof(err)));
}

static void test_validation_rejects_bad(void) {
  app_config_t c;
  config_defaults(&c);
  char err[64];

  strcpy(c.ap_password, "short");  // 5 chars < 8
  TEST_ASSERT_FALSE(config_validate(&c, err, sizeof(err)));

  config_defaults(&c);
  c.watchdog.enabled = true;
  c.watchdog.probe_count = 0;  // enabled but no probes
  TEST_ASSERT_FALSE(config_validate(&c, err, sizeof(err)));

  config_defaults(&c);
  c.watchdog.enabled = true;
  c.watchdog.power_off_ms = 100;  // below min
  TEST_ASSERT_FALSE(config_validate(&c, err, sizeof(err)));

  config_defaults(&c);
  c.wifi_enabled = true;
  c.wifi_ssid[0] = '\0';  // enabled but no ssid
  TEST_ASSERT_FALSE(config_validate(&c, err, sizeof(err)));
}

static void test_policy_strings(void) {
  boot_policy_t p;
  TEST_ASSERT_TRUE(boot_policy_from_str("always_on", &p));
  TEST_ASSERT_EQUAL_INT(BOOT_POLICY_ALWAYS_ON, (int)p);
  TEST_ASSERT_TRUE(boot_policy_from_str("restore_last", &p));
  TEST_ASSERT_EQUAL_INT(BOOT_POLICY_RESTORE_LAST, (int)p);
  TEST_ASSERT_TRUE(boot_policy_from_str("always_off", &p));
  TEST_ASSERT_EQUAL_INT(BOOT_POLICY_ALWAYS_OFF, (int)p);
  TEST_ASSERT_FALSE(boot_policy_from_str("bogus", &p));
  TEST_ASSERT_EQUAL_STRING("always_on", boot_policy_to_str(BOOT_POLICY_ALWAYS_ON));

  probe_type_t t;
  TEST_ASSERT_TRUE(probe_type_from_str("tcp", &t));
  TEST_ASSERT_EQUAL_INT(PROBE_TCP, (int)t);
  TEST_ASSERT_TRUE(probe_type_from_str("http", &t));
  TEST_ASSERT_EQUAL_INT(PROBE_HTTP, (int)t);
  TEST_ASSERT_FALSE(probe_type_from_str("nope", &t));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_defaults);
  RUN_TEST(test_validation_rejects_bad);
  RUN_TEST(test_policy_strings);
  return UNITY_END();
}
