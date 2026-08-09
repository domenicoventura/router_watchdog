// mono_time.h -- monotonic milliseconds since boot, used by all timers.
// Wraps after ~49.7 days; all logic uses wrap-safe unsigned subtraction.
#ifndef MONO_TIME_H
#define MONO_TIME_H

#include <esp_timer.h>
#include <stdint.h>

static inline uint32_t now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

#endif /* MONO_TIME_H */
