// mqtt_client.h -- event telemetry over MQTT (C).
// Publishes a JSON payload per event to `<topic>/event` while connected, and
// buffers events in RAM while offline (flushed on reconnect). Requires the
// esp-mqtt component (enabled via Kconfig). Best-effort, RAM-only.
//
// Thread safety: the esp-mqtt event handler runs on the mqtt task while the
// control task publishes events, so every lifecycle/state access goes through
// `lock`. `ack_q` receives PUBLISHED/ERROR msg ids so a caller can wait for
// the broker to acknowledge a specific QoS-1 publish (used before an OTA
// reboot so the final event is not lost).
//
// Lock discipline (important): the mqtt event handler always runs while the
// esp-mqtt task holds its internal recursive mutex (MQTT_API_LOCK), and it
// takes `lock` for its state updates. Therefore no path may hold `lock` while
// calling into esp-mqtt (esp_mqtt_client_publish does synchronous transport
// writes under MQTT_API_LOCK) or the two tasks deadlock on each other's
// mutexes. `publish_inflight` (guarded by `lock`) is the handshake that lets
// teardown wait for in-flight publishes to finish before freeing the handle.
#ifndef MQTT_CLIENT_H
#define MQTT_CLIENT_H

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "config_model.h"
#include "event_log.h"

// Events buffered while offline, flushed on reconnect. Survives client
// stop/start (STA down/up). Dropped oldest-first when full.
#define MQTT_PENDING_CAP 24u

typedef struct {
  bool enabled;
  char host[128];
  uint16_t port;
  char username[64];
  char password[64];
  char topic[96];
  bool tls;
  bool started;
  bool connected;
  void *client;  // esp_mqtt_client_handle_t
  log_event_t pending[MQTT_PENDING_CAP];  // ring; head = oldest
  uint8_t pending_count;
  uint8_t pending_head;
  // Publishes currently inside esp_mqtt_client_publish (transport write).
  // Guarded by `lock`; teardown waits for it to reach 0 before destroying the
  // client handle (prevents use-after-free).
  uint8_t publish_inflight;
  SemaphoreHandle_t lock;  // guards lifecycle + config fields
  QueueHandle_t ack_q;     // PUBLISHED/ERROR msg ids (int32_t)
} mqtt_client_t;

void mqtt_client_init(mqtt_client_t *m);
// Apply (or clear) MQTT config from an app config. Call on boot and on config
// change. A config change tears down any running client so the next start and
// the UI status reflect the new broker/topic; buffered events are discarded
// (they were queued for the old broker).
void mqtt_client_set_config(mqtt_client_t *m, const mqtt_config_t *cfg);
// Start the client (call once the STA link is up). Safe to call repeatedly.
void mqtt_client_start(mqtt_client_t *m);
// Stop and free the client (call when STA link drops). Pending events survive.
void mqtt_client_stop(mqtt_client_t *m);
// Publish one event as JSON on `<topic>/event` if enabled and connected.
// Returns false (and buffers the event) when offline or on transport error.
bool mqtt_client_publish_event(mqtt_client_t *m, const log_event_t *e);
// Publish one event and wait up to timeout_ms for its QoS-1 broker
// acknowledgement. Returns 0 on PUBACK; a negative code otherwise. When
// offline the event is buffered and this returns immediately (no wait).
int mqtt_client_publish_event_wait(mqtt_client_t *m, const log_event_t *e,
                                   uint32_t timeout_ms);
// Opportunistic flush of the offline buffer while connected; call from the
// control task once per second.
void mqtt_client_tick(mqtt_client_t *m);

#endif /* MQTT_CLIENT_H */