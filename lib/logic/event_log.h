// event_log.h -- fixed-capacity ring buffer of significant events (C).
// Only important transitions are recorded (never individual probe results).
// Kept in RAM; the device layer persists a debounced snapshot to NVS.
#ifndef EVENT_LOG_H
#define EVENT_LOG_H

#include <stdbool.h>
#include <stdint.h>

#define EVENT_LOG_CAPACITY 48u

typedef enum {
  EVT_BOOT = 0,
  EVT_RELAY_ON,
  EVT_RELAY_OFF,
  EVT_MANUAL_REBOOT,
  EVT_WATCHDOG_FAILURE,
  EVT_WATCHDOG_RECOVERY,
  EVT_WATCHDOG_RECOVERED,
  EVT_WATCHDOG_RECOVERY_FAILED,
  EVT_WATCHDOG_LOCKOUT,
  EVT_CONFIG_CHANGED,
  EVT_FACTORY_RESET,
  EVT_STA_CONNECTED,
  EVT_STA_DISCONNECTED,
  EVT_AP_STARTED,
  EVT_OTA_START,
  EVT_OTA_END,
  EVT_BUTTON_PRESS,
  EVT_CONFIG_ERROR,
  EVT_WATCHDOG_PAUSED,
  EVT_WATCHDOG_RESUMED,
  EVT_OTA_FAILED,
  EVT_COUNT
} event_type_t;

const char *event_type_to_str(event_type_t t);

typedef struct {
  event_type_t type;
  uint32_t uptime_ms;  // monotonic time of the event
  uint32_t wall_time;  // epoch seconds when NTP is synced, else 0
  char message[40];
} log_event_t;

typedef struct {
  log_event_t ring[EVENT_LOG_CAPACITY];
  uint8_t head;  // next write slot
  uint8_t size;
} event_log_t;

void event_log_init(event_log_t *log);
void event_log_add(event_log_t *log, event_type_t type, uint32_t uptime_ms,
                   uint32_t wall_time, const char *message);
void event_log_clear(event_log_t *log);
uint8_t event_log_size(const event_log_t *log);
// Index 0 = oldest event; NULL when out of range.
const log_event_t *event_log_at(const event_log_t *log, uint8_t i);
// Index 0 = newest event (convenient for display).
const log_event_t *event_log_newest(const event_log_t *log, uint8_t i);

#endif /* EVENT_LOG_H */
