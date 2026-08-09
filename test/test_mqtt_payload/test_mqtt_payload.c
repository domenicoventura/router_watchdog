#include <unity.h>

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "event_log.h"
#include "mqtt_payload.h"

static void make_event(event_type_t type, const char *msg, uint32_t uptime,
                       uint32_t wall, log_event_t *out) {
  memset(out, 0, sizeof(*out));
  out->type = type;
  out->uptime_ms = uptime;
  out->wall_time = wall;
  snprintf(out->message, sizeof(out->message), "%s", msg != NULL ? msg : "");
}

// Serialize and parse; returns the parsed object (caller frees) or NULL.
static cJSON *serialize_and_parse(const log_event_t *e, char *buf, size_t cap) {
  if (!mqtt_event_to_json(e, buf, cap)) return NULL;
  return cJSON_ParseWithLength(buf, strlen(buf));
}

static void test_valid_json_fields(void) {
  char buf[MQTT_PAYLOAD_SIZE];
  log_event_t ev;
  make_event(EVT_OTA_FAILED, "rollback to previous firmware", 123456u, 1750000000u, &ev);
  cJSON *doc = serialize_and_parse(&ev, buf, sizeof(buf));
  TEST_ASSERT_NOT_NULL(doc);

  cJSON *type = cJSON_GetObjectItemCaseSensitive(doc, "type");
  cJSON *msg = cJSON_GetObjectItemCaseSensitive(doc, "msg");
  cJSON *up = cJSON_GetObjectItemCaseSensitive(doc, "uptime_ms");
  cJSON *wall = cJSON_GetObjectItemCaseSensitive(doc, "wall_time");
  TEST_ASSERT_NOT_NULL(type);
  TEST_ASSERT_NOT_NULL(msg);
  TEST_ASSERT_NOT_NULL(up);
  TEST_ASSERT_NOT_NULL(wall);
  TEST_ASSERT_TRUE(cJSON_IsString(type));
  TEST_ASSERT_TRUE(cJSON_IsString(msg));
  TEST_ASSERT_TRUE(cJSON_IsNumber(up));
  TEST_ASSERT_TRUE(cJSON_IsNumber(wall));
  TEST_ASSERT_EQUAL_STRING("ota_failed", type->valuestring);
  TEST_ASSERT_EQUAL_STRING("rollback to previous firmware", msg->valuestring);
  // Both values fit in int32; cJSON exposes them via valueint.
  TEST_ASSERT_EQUAL_INT(123456, up->valueint);
  TEST_ASSERT_EQUAL_INT(1750000000, wall->valueint);
  cJSON_Delete(doc);
}

static void test_message_is_json_escaped(void) {
  char buf[MQTT_PAYLOAD_SIZE];
  log_event_t ev;
  // Quote, backslash, newline, tab, bell, and a raw control char (0x01).
  // Note the string concatenation: "\x01f" would parse as one hex escape.
  make_event(EVT_RELAY_ON, "a\"b\\c\nd\te\b" "\x01" "f", 7u, 0u, &ev);
  cJSON *doc = serialize_and_parse(&ev, buf, sizeof(buf));
  TEST_ASSERT_NOT_NULL(doc);
  cJSON *msg = cJSON_GetObjectItemCaseSensitive(doc, "msg");
  TEST_ASSERT_NOT_NULL(msg);
  TEST_ASSERT_TRUE(cJSON_IsString(msg));
  // cJSON unescapes the payload, so it must round-trip to the original bytes.
  TEST_ASSERT_EQUAL_STRING(ev.message, msg->valuestring);
  cJSON_Delete(doc);
}

static void test_long_message_truncates_safely_in_small_buffer(void) {
  char small[16];
  log_event_t ev;
  make_event(EVT_BOOT, "boot complete", 1u, 0u, &ev);
  bool ok = mqtt_event_to_json(&ev, small, sizeof(small));
  TEST_ASSERT_FALSE(ok);          // cannot fit in 16 bytes
  TEST_ASSERT_EQUAL_INT('\0', small[sizeof(small) - 1]);  // still NUL-terminated
}

static void test_zero_or_null_buffer_never_writes(void) {
  log_event_t ev;
  make_event(EVT_BOOT, "x", 1u, 0u, &ev);
  TEST_ASSERT_FALSE(mqtt_event_to_json(&ev, NULL, MQTT_PAYLOAD_SIZE));
  TEST_ASSERT_FALSE(mqtt_event_to_json(&ev, (char *)"", 0));
}

static void test_empty_message_is_valid(void) {
  char buf[MQTT_PAYLOAD_SIZE];
  log_event_t ev;
  make_event(EVT_STA_DISCONNECTED, "", 42u, 0u, &ev);
  cJSON *doc = serialize_and_parse(&ev, buf, sizeof(buf));
  TEST_ASSERT_NOT_NULL(doc);
  cJSON *msg = cJSON_GetObjectItemCaseSensitive(doc, "msg");
  TEST_ASSERT_NOT_NULL(msg);
  TEST_ASSERT_EQUAL_STRING("", msg->valuestring);
  cJSON_Delete(doc);
}

static void test_null_message_field_is_safe(void) {
  char buf[MQTT_PAYLOAD_SIZE];
  log_event_t ev;
  memset(&ev, 0, sizeof(ev));
  ev.type = EVT_BOOT;
  ev.uptime_ms = 5u;
  cJSON *doc = serialize_and_parse(&ev, buf, sizeof(buf));
  TEST_ASSERT_NOT_NULL(doc);
  cJSON *msg = cJSON_GetObjectItemCaseSensitive(doc, "msg");
  TEST_ASSERT_NOT_NULL(msg);
  TEST_ASSERT_EQUAL_STRING("", msg->valuestring);
  cJSON_Delete(doc);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_valid_json_fields);
  RUN_TEST(test_message_is_json_escaped);
  RUN_TEST(test_long_message_truncates_safely_in_small_buffer);
  RUN_TEST(test_zero_or_null_buffer_never_writes);
  RUN_TEST(test_empty_message_is_valid);
  RUN_TEST(test_null_message_field_is_safe);
  return UNITY_END();
}