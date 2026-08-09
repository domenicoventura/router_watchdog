#include "event_log.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

const char *event_type_to_str(event_type_t t) {
  switch (t) {
    case EVT_BOOT: return "boot";
    case EVT_RELAY_ON: return "relay_on";
    case EVT_RELAY_OFF: return "relay_off";
    case EVT_MANUAL_REBOOT: return "manual_reboot";
    case EVT_WATCHDOG_FAILURE: return "watchdog_failure";
    case EVT_WATCHDOG_RECOVERY: return "watchdog_recovery";
    case EVT_WATCHDOG_RECOVERED: return "watchdog_recovered";
    case EVT_WATCHDOG_RECOVERY_FAILED: return "watchdog_recovery_failed";
    case EVT_WATCHDOG_LOCKOUT: return "watchdog_lockout";
    case EVT_CONFIG_CHANGED: return "config_changed";
    case EVT_FACTORY_RESET: return "factory_reset";
    case EVT_STA_CONNECTED: return "sta_connected";
    case EVT_STA_DISCONNECTED: return "sta_disconnected";
    case EVT_AP_STARTED: return "ap_started";
    case EVT_OTA_START: return "ota_start";
    case EVT_OTA_END: return "ota_end";
    case EVT_BUTTON_PRESS: return "button_press";
    case EVT_CONFIG_ERROR: return "config_error";
    case EVT_WATCHDOG_PAUSED: return "watchdog_paused";
    case EVT_WATCHDOG_RESUMED: return "watchdog_resumed";
    case EVT_OTA_FAILED: return "ota_failed";
    case EVT_COUNT: break;
  }
  return "unknown";
}

void event_log_init(event_log_t *log) {
  memset(log->ring, 0, sizeof(log->ring));
  log->head = 0;
  log->size = 0;
}

void event_log_add(event_log_t *log, event_type_t type, uint32_t uptime_ms,
                   uint32_t wall_time, const char *message) {
  log_event_t *ev = &log->ring[log->head];
  ev->type = type;
  ev->uptime_ms = uptime_ms;
  ev->wall_time = wall_time;
  snprintf(ev->message, sizeof(ev->message), "%s", message != NULL ? message : "");
  log->head = (uint8_t)((log->head + 1) % EVENT_LOG_CAPACITY);
  if (log->size < EVENT_LOG_CAPACITY) log->size++;
}

void event_log_clear(event_log_t *log) {
  log->size = 0;
  log->head = 0;
}

uint8_t event_log_size(const event_log_t *log) { return log->size; }

const log_event_t *event_log_at(const event_log_t *log, uint8_t i) {
  if (i >= log->size) return NULL;
  uint8_t idx = (uint8_t)((log->head + EVENT_LOG_CAPACITY - log->size + i) % EVENT_LOG_CAPACITY);
  return &log->ring[idx];
}

const log_event_t *event_log_newest(const event_log_t *log, uint8_t i) {
  if (i >= log->size) return NULL;
  uint8_t idx = (uint8_t)((log->head - 1 - i + EVENT_LOG_CAPACITY) % EVENT_LOG_CAPACITY);
  return &log->ring[idx];
}
