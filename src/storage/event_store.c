#include "event_store.h"

#include <nvs_flash.h>
#include <stdlib.h>
#include <string.h>

#include "system/logger.h"
#include "system/mono_time.h"

#define NVS_NAMESPACE "rw"
#define KEY_EVENTS "events"
#define PERSISTED_MAX 24u
#define MAGIC 0x5257u  // "RW"
// Record layout: u8 type, u32 uptime, u32 wall, char[40] message.
#define RECORD_SIZE 49u
#define BLOB_SIZE (4u + PERSISTED_MAX * RECORD_SIZE)

static nvs_handle_t nvs;
static bool nvs_ready = false;
static bool dirty = false;
static uint32_t last_write_ms = 0;
static uint32_t retry_after_ms = 0;

void event_store_init(void) {
  dirty = false;
  last_write_ms = 0;
  retry_after_ms = 0;
  nvs_ready = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs) == ESP_OK;
  if (!nvs_ready) LOG_E("ev", "nvs_open failed");
}

void event_store_restore(event_log_t *log) {
  if (!nvs_ready || log == NULL) return;
  uint8_t buf[BLOB_SIZE];
  size_t got = BLOB_SIZE;
  if (nvs_get_blob(nvs, KEY_EVENTS, buf, &got) != ESP_OK || got < 4) return;

  uint16_t magic, count;
  memcpy(&magic, buf, 2);
  memcpy(&count, buf + 2, 2);
  if (magic != MAGIC) {
    LOG_W("ev", "event log header invalid, discarding");
    return;
  }
  if (count > PERSISTED_MAX) count = PERSISTED_MAX;
  if (got < 4u + (size_t)count * RECORD_SIZE) {
    LOG_W("ev", "event log truncated, discarding");
    return;
  }
  for (uint16_t i = 0; i < count; i++) {
    const uint8_t *r = buf + 4 + i * RECORD_SIZE;
    log_event_t ev;
    ev.type = (event_type_t)r[0];
    memcpy(&ev.uptime_ms, r + 1, 4);
    memcpy(&ev.wall_time, r + 5, 4);
    memcpy(ev.message, r + 9, 40);
    ev.message[39] = '\0';
    event_log_add(log, ev.type, ev.uptime_ms, ev.wall_time, ev.message);
  }
}

void event_store_mark_dirty(void) { dirty = true; }

// Write the current event log snapshot to NVS. The blob is ~1.2 KB; it is
// heap-allocated because this runs on the control task (4 KB stack), which
// previously overflowed with a large stack frame. Returns true on success.
static bool write_snapshot(const event_log_t *log) {
  uint16_t count = event_log_size(log) > PERSISTED_MAX ? PERSISTED_MAX : event_log_size(log);
  uint8_t *buf = malloc(BLOB_SIZE);
  if (buf == NULL) {
    LOG_E("ev", "event log save: out of memory");
    return false;
  }
  uint16_t magic = MAGIC;
  memcpy(buf, &magic, 2);
  memcpy(buf + 2, &count, 2);
  for (uint8_t i = 0; i < count; i++) {
    const log_event_t *ev = event_log_at(log, (uint8_t)(event_log_size(log) - count + i));
    if (ev == NULL) continue;
    uint8_t *r = buf + 4 + i * RECORD_SIZE;
    r[0] = (uint8_t)ev->type;
    memcpy(r + 1, &ev->uptime_ms, 4);
    memcpy(r + 5, &ev->wall_time, 4);
    memcpy(r + 9, ev->message, 40);
  }
  esp_err_t err = nvs_set_blob(nvs, KEY_EVENTS, buf, 4 + count * RECORD_SIZE);
  if (err == ESP_OK) err = nvs_commit(nvs);
  free(buf);
  return err == ESP_OK;
}

bool event_store_flush(const event_log_t *log) {
  if (!nvs_ready || log == NULL) return false;
  // Bypass the debounce/retry gate so this snapshot is written right now.
  if (!write_snapshot(log)) {
    // On failure dirty stays set (if it was) and the normal tick retries.
    dirty = true;
    return false;
  }
  last_write_ms = now_ms();
  retry_after_ms = 0;
  dirty = false;
  return true;
}

void event_store_tick(const event_log_t *log) {
  if (!nvs_ready || log == NULL || !dirty) return;
  uint32_t now = now_ms();
  if (retry_after_ms != 0 && now < retry_after_ms) return;
  if (last_write_ms != 0 && now - last_write_ms < 2000) return;

  if (!write_snapshot(log)) {
    LOG_E("ev", "event log save failed");
    retry_after_ms = now + 2000;
    return;
  }
  last_write_ms = now;
  retry_after_ms = 0;
  dirty = false;
}
