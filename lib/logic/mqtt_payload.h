// mqtt_payload.h -- serialize log events into MQTT JSON payloads (C).
// Pure C with no ESP-IDF dependencies so it can be unit-tested on the host.
#ifndef MQTT_PAYLOAD_H
#define MQTT_PAYLOAD_H

#include <stdbool.h>
#include <stddef.h>

#include "event_log.h"

// Upper bound for one serialized event. The message field is at most 39
// characters and worst case (all control characters) expands 6x, so 384
// bytes always fits a real event.
#define MQTT_PAYLOAD_SIZE 384u

// Serialize one event as `{"type":"...","msg":"...","uptime_ms":N,"wall_time":N}`
// into `out`. The message field is JSON-escaped so arbitrary text cannot break
// the payload. The output is always NUL-terminated.
// Returns true when the complete payload was written; false when it had to be
// truncated (the buffer still holds a NUL-terminated prefix).
bool mqtt_event_to_json(const log_event_t *e, char *out, size_t out_cap);

#endif /* MQTT_PAYLOAD_H */