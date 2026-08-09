// event_store.h -- persists a debounced snapshot of the RAM event log to NVS.
#ifndef EVENT_STORE_H
#define EVENT_STORE_H

#include <stdbool.h>
#include <stdint.h>

#include "event_log.h"

void event_store_init(void);
void event_store_restore(event_log_t *log);  // fill the ring buffer from NVS
void event_store_mark_dirty(void);
void event_store_tick(const event_log_t *log);  // flush at most once every 2 s
// Flush the latest snapshot to NVS immediately (bypasses the 2 s debounce).
// Returns true when the write succeeded; on failure the normal tick retries.
bool event_store_flush(const event_log_t *log);

#endif /* EVENT_STORE_H */
