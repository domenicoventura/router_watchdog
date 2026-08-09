// mqtt_client.c -- event telemetry over MQTT (C).
//
// Wraps the esp-mqtt component. The device has no wall clock offline, so event
// payloads carry both the monotonic uptime_ms and the NTP wall_time (0 when
// unsynced). Events are published while connected and buffered in RAM when
// offline (STA down or connecting); the buffer flushes on the next CONNECTED
// and opportunistically once per second while connected. It is best-effort RAM
// only (not durable across power loss) and drops oldest-first when full.
//
// All configuration/state access goes through `lock` because the esp-mqtt
// event handler runs on the mqtt task while the control task publishes. The
// `ack_q` receives PUBLISHED/ERROR msg_ids so a caller can wait for the broker
// to acknowledge a specific QoS-1 publish (used before an OTA reboot).
#include "mqtt_client.h"

#include <mqtt_client.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/task.h"
#include "mqtt_payload.h"
#include "system/logger.h"

// How many buffered events pending_flush() copies per pass. Kept small because
// the flush runs on the control task (4 KB stack) via mqtt_client_tick() and
// on the esp-mqtt task at CONNECTED; a big stack buffer here could overflow
// either and panic the device.
#define MQTT_FLUSH_CHUNK 8u

void mqtt_client_init(mqtt_client_t *m) {
  memset(m, 0, sizeof(*m));
  strcpy(m->topic, "plug");
  m->port = 1883;
  m->pending_count = 0;
  m->pending_head = 0;
  if (m->lock == NULL) m->lock = xSemaphoreCreateMutex();
  // Big enough for a full flush pass plus the OTA-end publish wait, so an ack
  // is never dropped and the OTA reboot is not delayed by a 3 s timeout.
  if (m->ack_q == NULL) m->ack_q = xQueueCreate(32, sizeof(int32_t));
}

// Serialize one event to JSON. The message field is escaped by the pure
// mqtt_payload module so arbitrary text (e.g. a probe target or error string)
// can never break the payload. Worst case (39 control chars) fits in
// MQTT_PAYLOAD_SIZE; on the rare truncation the payload is still published
// with a warning.
static char *event_to_json(const log_event_t *e) {
  char *out = malloc(MQTT_PAYLOAD_SIZE);
  if (out == NULL) return NULL;
  if (!mqtt_event_to_json(e, out, MQTT_PAYLOAD_SIZE)) {
    LOG_W("mqtt", "event payload truncated");
  }
  return out;
}

// Serialize + publish one event (actual transport call). Returns the msg id
// (>= 0) once the esp-mqtt client accepted it, or -1 when offline/unavailable
// (the caller buffers the event). QoS 1: the broker acknowledges with PUBACK.
//
// The esp-mqtt call itself happens WITHOUT `lock`: esp_mqtt_client_publish
// writes synchronously to the transport while holding esp-mqtt's internal
// recursive mutex, and our event handler runs (on the mqtt task) while that
// mutex is held too. Holding `lock` across the call would invert the lock
// order and deadlock the two tasks. `publish_inflight` is the counter that
// keeps teardown from freeing the handle while this call is in progress.
static int do_publish(mqtt_client_t *m, const log_event_t *e) {
  esp_mqtt_client_handle_t c = NULL;
  bool connected = false;
  char topic[128];
  if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
  c = (esp_mqtt_client_handle_t)m->client;
  connected = m->connected;
  snprintf(topic, sizeof(topic), "%s/event", m->topic[0] ? m->topic : "plug");
  if (c == NULL || !connected) {
    if (m->lock != NULL) xSemaphoreGive(m->lock);
    return -1;
  }
  m->publish_inflight++;
  if (m->lock != NULL) xSemaphoreGive(m->lock);

  int id = -1;
  char *payload = event_to_json(e);
  if (payload == NULL) {
    LOG_E("mqtt", "event serialization failed");
  } else {
    id = esp_mqtt_client_publish(c, topic, payload, 0, 1, 0);
    free(payload);
    if (id < 0) {
      LOG_W("mqtt", "publish failed on %s (type=%s)", topic, event_type_to_str(e->type));
    } else {
      LOG_I("mqtt", "published event %s on %s (id %d)", event_type_to_str(e->type),
            topic, id);
    }
  }

  if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
  m->publish_inflight--;
  if (m->lock != NULL) xSemaphoreGive(m->lock);
  return id;
}

// Queue an event into the offline ring (drops oldest when full).
static void pending_push(mqtt_client_t *m, const log_event_t *e) {
  if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
  m->pending[(m->pending_head + m->pending_count) % MQTT_PENDING_CAP] = *e;
  if (m->pending_count < MQTT_PENDING_CAP) {
    m->pending_count++;
  } else {
    m->pending_head = (m->pending_head + 1) % MQTT_PENDING_CAP;  // evict oldest
    if (m->lock != NULL) xSemaphoreGive(m->lock);
    LOG_W("mqtt", "pending overflow, dropped oldest event");
    return;
  }
  if (m->lock != NULL) xSemaphoreGive(m->lock);
}

// Flush buffered events oldest-first in small chunks so the stack footprint
// stays tiny (this runs on the 4 KB control task and the esp-mqtt task).
// Best-effort: on transport failure an event is re-buffered instead of dropped
// and the flush stops; the next connect or tick retries. Caller must not hold
// `lock`.
static void pending_flush(mqtt_client_t *m) {
  for (;;) {
    log_event_t buf[MQTT_FLUSH_CHUNK];
    uint8_t n = 0;
    if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
    while (m->pending_count > 0 && n < MQTT_FLUSH_CHUNK) {
      buf[n++] = m->pending[m->pending_head];
      m->pending_head = (m->pending_head + 1) % MQTT_PENDING_CAP;
      m->pending_count--;
    }
    if (m->lock != NULL) xSemaphoreGive(m->lock);
    if (n == 0) break;

    uint8_t kept = 0;
    for (uint8_t i = 0; i < n; i++) {
      if (do_publish(m, &buf[i]) < 0) {
        pending_push(m, &buf[i]);
        kept++;
      }
    }
    if (kept > 0) {
      LOG_W("mqtt", "%u event(s) still buffered, will retry on next connect",
            (unsigned)kept);
      break;
    }
  }
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id,
                               void *event_data) {
  mqtt_client_t *m = (mqtt_client_t *)handler_args;
  esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;
  (void)base;
  switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED: {
      char host[128];
      char topic[128];
      uint16_t port = 0;
      if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
      m->connected = true;
      snprintf(host, sizeof(host), "%s", m->host);
      port = m->port;
      snprintf(topic, sizeof(topic), "%s/event", m->topic[0] ? m->topic : "plug");
      if (m->lock != NULL) xSemaphoreGive(m->lock);
      LOG_I("mqtt", "connected to %s:%u, publishing on \"%s\"", host, (unsigned)port,
            topic);
      pending_flush(m);
      break;
    }
    case MQTT_EVENT_DISCONNECTED: {
      bool enabled = false;
      if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
      m->connected = false;
      enabled = m->enabled;
      if (m->lock != NULL) xSemaphoreGive(m->lock);
      if (enabled) LOG_W("mqtt", "disconnected");
      break;
    }
    case MQTT_EVENT_ERROR: {
      bool enabled = false;
      bool started = false;
      if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
      enabled = m->enabled;
      started = m->started;
      if (m->lock != NULL) xSemaphoreGive(m->lock);
      if (enabled && started) LOG_W("mqtt", "event error");
      // Report the failed publish id (if any) so waiters stop waiting.
      if (event != NULL && event->msg_id > 0 && m->ack_q != NULL) {
        int32_t id = event->msg_id;
        xQueueSend(m->ack_q, &id, 0);
      }
      break;
    }
    case MQTT_EVENT_PUBLISHED:
      if (event != NULL && event->msg_id > 0 && m->ack_q != NULL) {
        int32_t id = event->msg_id;
        xQueueSend(m->ack_q, &id, 0);
      }
      break;
    default:
      break;
  }
}

// Detach the client handle from the state and free it once no publish is in
// flight. Never called with `lock` held: esp_mqtt_client_destroy waits for the
// mqtt task to exit, and that task may be dispatching an event to our handler,
// which takes `lock` -- holding it here would deadlock. publish_inflight
// guarantees the handle is not in use when it is freed.
static void mqtt_client_teardown(mqtt_client_t *m) {
  esp_mqtt_client_handle_t c = NULL;
  if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
  c = (esp_mqtt_client_handle_t)m->client;
  m->client = NULL;
  m->started = false;
  m->connected = false;
  if (m->lock != NULL) xSemaphoreGive(m->lock);

  // Drain in-flight publishes (bounded: the synchronous transport write has
  // its own timeout). New publishes see client == NULL and buffer instead.
  for (;;) {
    uint8_t inflight = 0;
    if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
    inflight = m->publish_inflight;
    if (m->lock != NULL) xSemaphoreGive(m->lock);
    if (inflight == 0) break;
    vTaskDelay(pdMS_TO_TICKS(10));
  }

  if (c != NULL) esp_mqtt_client_destroy(c);
}

void mqtt_client_start(mqtt_client_t *m) {
  if (m == NULL) return;
  if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
  if (m->started || m->client != NULL || !m->enabled || m->host[0] == '\0') {
    if (m->lock != NULL) xSemaphoreGive(m->lock);
    return;
  }

  esp_mqtt_client_config_t cfg = {0};
  cfg.broker.address.hostname = m->host;
  cfg.broker.address.port = m->port;
  cfg.broker.address.transport = m->tls ? MQTT_TRANSPORT_OVER_SSL : MQTT_TRANSPORT_OVER_TCP;
  if (m->username[0] != '\0') {
    cfg.credentials.username = m->username;
    cfg.credentials.authentication.password = m->password;
  }
  cfg.session.protocol_ver = MQTT_PROTOCOL_V_3_1_1;
  // 1 s instead of the 10 s default: while the broker is unreachable the
  // client retries sooner (better for a watchdog), and teardown is bounded --
  // esp_mqtt_client_destroy waits for the task, which sleeps in 0.5 x
  // reconnect_timeout_ms slices while waiting to reconnect.
  cfg.network.reconnect_timeout_ms = 1000;

  // Safe to hold `lock` here: esp_mqtt_client_start only spawns the mqtt task
  // and returns; the task cannot hold MQTT_API_LOCK before it exists, so there
  // is no lock-order inversion. Storing the handle under the lock also makes
  // a concurrent stop/set_config see it immediately instead of freeing it.
  esp_mqtt_client_handle_t c = esp_mqtt_client_init(&cfg);
  if (c == NULL) {
    if (m->lock != NULL) xSemaphoreGive(m->lock);
    LOG_E("mqtt", "client init failed");
    return;
  }
  esp_mqtt_client_register_event(c, MQTT_EVENT_ANY, mqtt_event_handler, m);
  m->client = (void *)c;
  m->started = true;
  esp_err_t err = esp_mqtt_client_start(c);
  if (err != ESP_OK) {
    m->client = NULL;
    m->started = false;
    if (m->lock != NULL) xSemaphoreGive(m->lock);
    // No mqtt task was created, so destroying outside the lock is immediate.
    esp_mqtt_client_destroy(c);
    LOG_E("mqtt", "client start failed");
    return;
  }
  LOG_I("mqtt", "starting broker %s:%u%s", m->host, (unsigned)m->port,
        m->tls ? " (TLS)" : "");
  if (m->lock != NULL) xSemaphoreGive(m->lock);
}

void mqtt_client_stop(mqtt_client_t *m) {
  if (m == NULL) return;
  mqtt_client_teardown(m);
  // The pending ring survives: events keep buffering until the next connect.
}

void mqtt_client_set_config(mqtt_client_t *m, const mqtt_config_t *cfg) {
  if (m == NULL) return;
  // A config change invalidates the running connection (new broker/topic/
  // credentials): tear the client down so the next start reflects it. Events
  // buffered for the old broker are discarded.
  mqtt_client_teardown(m);
  if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
  if (cfg == NULL) {
    m->enabled = false;
    m->host[0] = '\0';
    m->port = 1883;
    m->username[0] = '\0';
    m->password[0] = '\0';
    strcpy(m->topic, "plug");
    m->tls = false;
    m->pending_count = 0;
    m->pending_head = 0;
  } else {
    m->enabled = cfg->enabled;
    snprintf(m->host, sizeof(m->host), "%s", cfg->host);
    m->port = cfg->port;
    snprintf(m->username, sizeof(m->username), "%s", cfg->username);
    snprintf(m->password, sizeof(m->password), "%s", cfg->password);
    snprintf(m->topic, sizeof(m->topic), "%s", cfg->topic);
    m->tls = cfg->tls;
    // Events queued for a previous broker/topic are invalid now.
    m->pending_count = 0;
    m->pending_head = 0;
  }
  if (m->lock != NULL) xSemaphoreGive(m->lock);
}

bool mqtt_client_publish_event(mqtt_client_t *m, const log_event_t *e) {
  if (m == NULL || e == NULL) return false;
  bool enabled = false;
  if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
  enabled = m->enabled;
  if (m->lock != NULL) xSemaphoreGive(m->lock);
  if (!enabled) return false;
  int id = do_publish(m, e);
  if (id < 0) {
    // Offline or the transport refused it: buffer for the next connect.
    pending_push(m, e);
    return false;
  }
  return true;
}

int mqtt_client_publish_event_wait(mqtt_client_t *m, const log_event_t *e,
                                   uint32_t timeout_ms) {
  if (m == NULL || e == NULL) return -2;
  bool enabled = false;
  if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
  enabled = m->enabled;
  if (m->lock != NULL) xSemaphoreGive(m->lock);
  if (!enabled) return -2;

  // Drain acknowledgements that arrived before this publish so the first ack
  // we receive belongs to our message (or a concurrent flush, which we skip).
  int32_t stale;
  while (m->ack_q != NULL && xQueueReceive(m->ack_q, &stale, 0) == pdTRUE) {}

  int id = do_publish(m, e);
  if (id < 0) {
    pending_push(m, e);  // offline: best-effort buffer, no wait
    return id;
  }

  uint32_t waited = 0;
  while (waited < timeout_ms) {
    int32_t ack = 0;
    BaseType_t got = pdFALSE;
    if (m->ack_q != NULL) {
      got = xQueueReceive(m->ack_q, &ack, pdMS_TO_TICKS(50));
    } else {
      vTaskDelay(pdMS_TO_TICKS(50));
    }
    waited += 50;
    if (got == pdTRUE && ack == id) return 0;  // broker confirmed (QoS 1 PUBACK)
    // ack for another message (or none yet): keep waiting for ours
  }
  LOG_W("mqtt", "publish %s not acked within %lu ms", event_type_to_str(e->type),
        (unsigned long)timeout_ms);
  return -3;
}

void mqtt_client_tick(mqtt_client_t *m) {
  if (m == NULL) return;
  bool connected = false;
  bool has_client = false;
  uint8_t n = 0;
  if (m->lock != NULL) xSemaphoreTake(m->lock, portMAX_DELAY);
  has_client = m->client != NULL;
  connected = m->connected;
  n = m->pending_count;
  if (m->lock != NULL) xSemaphoreGive(m->lock);
  if (has_client && connected && n > 0) pending_flush(m);
}
