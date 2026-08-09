// watchdog_engine.h -- network watchdog state machine with hysteresis (C).
// All timers are explicit `now_ms` monotonic time (esp_timer).
//
//   Healthy --failures>=threshold--> Suspect --failures>=threshold+confirm--> cycle
//   (cycle) --> Grace (target booting) --> Recovering --successes>=threshold--> Healthy
//   Recovering failures --> another cycle, or Lockout when the rate limit is hit.
#ifndef WATCHDOG_ENGINE_H
#define WATCHDOG_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

#include "config_model.h"
#include "rate_limiter.h"

typedef enum {
  WD_HEALTHY = 0,      // monitoring normally
  WD_SUSPECT,          // consecutive failures reached failure_threshold
  WD_CYCLE_ACTIVE,     // a power cycle was requested and is being executed
  WD_GRACE,            // relay powered back on, waiting out boot_grace
  WD_RECOVERING,       // monitoring again after a cycle, needs success_threshold
  WD_LOCKOUT,          // rate limit exhausted
  WD_PAUSED            // manual override (user controls the relay)
} wd_state_t;

const char *wd_state_to_str(wd_state_t s);

typedef struct {
  watchdog_config_t cfg;
  rate_limiter_t limiter;
  wd_state_t state;
  uint32_t failures;
  uint32_t successes;
  uint32_t grace_start_ms;
  bool cycle_requested;
} watchdog_engine_t;

void wd_init(watchdog_engine_t *e);
void wd_set_config(watchdog_engine_t *e, const watchdog_config_t *cfg);
void wd_reset(watchdog_engine_t *e);

// Feed one combined probe cycle result (true = healthy per the configured mode).
void wd_probe_cycle(watchdog_engine_t *e, bool ok, uint32_t now_ms);
// The app started executing the requested power cycle.
void wd_power_cycle_started(watchdog_engine_t *e, uint32_t now_ms);
// The relay has been powered back on after the OFF interval.
void wd_power_on_completed(watchdog_engine_t *e, uint32_t now_ms);
void wd_tick(watchdog_engine_t *e, uint32_t now_ms);

// Manual override.
void wd_pause(watchdog_engine_t *e, uint32_t now_ms);
void wd_resume(watchdog_engine_t *e, uint32_t now_ms);
void wd_reset_counters(watchdog_engine_t *e, uint32_t now_ms);
void wd_clear_lockout(watchdog_engine_t *e, uint32_t now_ms);

bool wd_cycle_requested(const watchdog_engine_t *e);
bool wd_accepts_probes(const watchdog_engine_t *e);

wd_state_t wd_state(const watchdog_engine_t *e);
uint32_t wd_failures(const watchdog_engine_t *e);
uint32_t wd_successes(const watchdog_engine_t *e);
uint16_t wd_reboots_in_window(watchdog_engine_t *e, uint32_t now_ms);
bool wd_locked(watchdog_engine_t *e, uint32_t now_ms);
uint32_t wd_lockout_ends(watchdog_engine_t *e, uint32_t now_ms);
uint32_t wd_grace_remaining(const watchdog_engine_t *e, uint32_t now_ms);
const watchdog_config_t *wd_config(const watchdog_engine_t *e);

#endif /* WATCHDOG_ENGINE_H */
