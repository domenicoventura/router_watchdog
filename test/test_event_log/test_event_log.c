#include <unity.h>

#include <stdio.h>

#include "event_log.h"

static void test_basic_add_and_get(void) {
  event_log_t log;
  event_log_init(&log);
  event_log_add(&log, EVT_BOOT, 1000, 0, "boot complete");
  event_log_add(&log, EVT_RELAY_ON, 5000, 0, "manual on");
  TEST_ASSERT_EQUAL_INT(2, event_log_size(&log));
  TEST_ASSERT_EQUAL_INT(EVT_BOOT, (int)event_log_at(&log, 0)->type);  // oldest first
  TEST_ASSERT_EQUAL_INT(EVT_RELAY_ON, (int)event_log_at(&log, 1)->type);
  TEST_ASSERT_EQUAL_STRING("boot complete", event_log_at(&log, 0)->message);
  TEST_ASSERT_EQUAL_INT(1000, event_log_at(&log, 0)->uptime_ms);
  TEST_ASSERT_EQUAL_INT(EVT_RELAY_ON, (int)event_log_newest(&log, 0)->type);
}

static void test_ring_eviction(void) {
  event_log_t log;
  event_log_init(&log);
  for (int i = 0; i < EVENT_LOG_CAPACITY + 10; i++) {
    char msg[16];
    snprintf(msg, sizeof(msg), "evt %d", i);
    event_log_add(&log, EVT_CONFIG_CHANGED, (uint32_t)(i * 100), 0, msg);
  }
  TEST_ASSERT_EQUAL_INT(EVENT_LOG_CAPACITY, event_log_size(&log));
  // oldest 10 events were evicted; the oldest survivor is #10
  TEST_ASSERT_EQUAL_STRING("evt 10", event_log_at(&log, 0)->message);
  TEST_ASSERT_EQUAL_STRING("evt 57", event_log_newest(&log, 0)->message);
}

static void test_clear(void) {
  event_log_t log;
  event_log_init(&log);
  event_log_add(&log, EVT_BOOT, 1, 0, "x");
  event_log_clear(&log);
  TEST_ASSERT_EQUAL_INT(0, event_log_size(&log));
  TEST_ASSERT_NULL(event_log_at(&log, 0));
}

static void test_null_message_safe(void) {
  event_log_t log;
  event_log_init(&log);
  event_log_add(&log, EVT_BOOT, 1, 0, NULL);
  TEST_ASSERT_EQUAL_STRING("", event_log_at(&log, 0)->message);
}

static void test_wall_time_roundtrip(void) {
  event_log_t log;
  event_log_init(&log);
  event_log_add(&log, EVT_WATCHDOG_LOCKOUT, 50000, 1750000000, "lockout");
  const log_event_t *e = event_log_at(&log, 0);
  TEST_ASSERT_EQUAL_INT(50000, e->uptime_ms);
  TEST_ASSERT_EQUAL_INT(1750000000, e->wall_time);
}

static void test_ota_failed_type_and_string(void) {
  event_log_t log;
  event_log_init(&log);
  event_log_add(&log, EVT_OTA_FAILED, 100, 0, "image invalid");
  const log_event_t *e = event_log_at(&log, 0);
  TEST_ASSERT_EQUAL_INT(EVT_OTA_FAILED, (int)e->type);
  TEST_ASSERT_EQUAL_STRING("ota_failed", event_type_to_str(e->type));
  TEST_ASSERT_EQUAL_STRING("image invalid", e->message);
  // The failed-upload event must be distinct from the success event.
  TEST_ASSERT_NOT_EQUAL_INT(EVT_OTA_END, (int)e->type);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_basic_add_and_get);
  RUN_TEST(test_ring_eviction);
  RUN_TEST(test_clear);
  RUN_TEST(test_null_message_safe);
  RUN_TEST(test_wall_time_roundtrip);
  RUN_TEST(test_ota_failed_type_and_string);
  return UNITY_END();
}
