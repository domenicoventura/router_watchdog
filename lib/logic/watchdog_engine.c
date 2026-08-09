#include "watchdog_engine.h"

const char *wd_state_to_str(wd_state_t s) {
  switch (s) {
    case WD_HEALTHY: return "healthy";
    case WD_SUSPECT: return "suspect";
    case WD_CYCLE_ACTIVE: return "cycle";
    case WD_GRACE: return "grace";
    case WD_RECOVERING: return "recovering";
    case WD_LOCKOUT: return "lockout";
    case WD_PAUSED: return "paused";
  }
  return "unknown";
}

void wd_init(watchdog_engine_t *e) {
  e->cfg.enabled = false;
  e->state = WD_HEALTHY;
  e->failures = 0;
  e->successes = 0;
  e->grace_start_ms = 0;
  e->cycle_requested = false;
  rate_limiter_init(&e->limiter, 3, 3600000);
}

void wd_set_config(watchdog_engine_t *e, const watchdog_config_t *cfg) {
  e->cfg = *cfg;
  rate_limiter_set_limits(&e->limiter, cfg->max_reboots, cfg->window_ms);
  wd_reset(e);
}

void wd_reset(watchdog_engine_t *e) {
  e->state = WD_HEALTHY;
  e->failures = 0;
  e->successes = 0;
  e->cycle_requested = false;
  rate_limiter_reset(&e->limiter);
}

static void trigger_cycle(watchdog_engine_t *e, uint32_t now_ms) {
  if (rate_limiter_allow(&e->limiter, now_ms)) {
    e->cycle_requested = true;
    e->state = WD_CYCLE_ACTIVE;
  } else {
    e->state = WD_LOCKOUT;  // rate limit exhausted, no more cycles
  }
}

void wd_probe_cycle(watchdog_engine_t *e, bool ok, uint32_t now_ms) {
  if (!e->cfg.enabled) return;
  if (e->state != WD_HEALTHY && e->state != WD_SUSPECT && e->state != WD_RECOVERING)
    return;  // probes are meaningless while cycling / paused / locked out

  if (ok) {
    e->successes++;
    e->failures = 0;
    if (e->state == WD_RECOVERING && e->successes >= e->cfg.success_threshold) {
      // Target recovered: the power cycle worked.
      e->state = WD_HEALTHY;
      e->successes = 0;
    } else if (e->state == WD_SUSPECT) {
      // Came back on its own before any action was taken.
      e->state = WD_HEALTHY;
      e->successes = 0;
    }
    return;
  }

  e->successes = 0;
  e->failures++;
  const uint32_t trigger = (uint32_t)e->cfg.failure_threshold + e->cfg.confirm_failures;
  if (e->state == WD_RECOVERING) {
    // The previous power cycle did not bring the target back.
    if (e->failures >= e->cfg.failure_threshold) trigger_cycle(e, now_ms);
  } else {
    if (e->failures >= trigger) {
      trigger_cycle(e, now_ms);
    } else if (e->failures >= e->cfg.failure_threshold) {
      e->state = WD_SUSPECT;
    }
  }
}

void wd_power_cycle_started(watchdog_engine_t *e, uint32_t now_ms) {
  (void)now_ms;
  e->cycle_requested = false;
  // state stays WD_CYCLE_ACTIVE until the relay reports power-on.
}

void wd_power_on_completed(watchdog_engine_t *e, uint32_t now_ms) {
  e->state = WD_GRACE;
  e->grace_start_ms = now_ms;
  e->failures = 0;
  e->successes = 0;
}

void wd_tick(watchdog_engine_t *e, uint32_t now_ms) {
  if (e->state == WD_GRACE) {
    if (now_ms - e->grace_start_ms >= e->cfg.boot_grace_ms) {
      e->state = WD_RECOVERING;
      e->failures = 0;
      e->successes = 0;
    }
  } else if (e->state == WD_LOCKOUT) {
    // Auto-release once the window has slid far enough.
    if (!rate_limiter_locked(&e->limiter, now_ms)) {
      e->state = WD_HEALTHY;
      e->failures = 0;
      e->successes = 0;
    }
  }
}

void wd_pause(watchdog_engine_t *e, uint32_t now_ms) {
  (void)now_ms;
  e->state = WD_PAUSED;
  e->failures = 0;
  e->successes = 0;
}

void wd_resume(watchdog_engine_t *e, uint32_t now_ms) {
  (void)now_ms;
  e->state = WD_HEALTHY;
  e->failures = 0;
  e->successes = 0;
}

void wd_reset_counters(watchdog_engine_t *e, uint32_t now_ms) {
  (void)now_ms;
  e->failures = 0;
  e->successes = 0;
}

void wd_clear_lockout(watchdog_engine_t *e, uint32_t now_ms) {
  (void)now_ms;
  rate_limiter_reset(&e->limiter);
  e->state = WD_HEALTHY;
  e->failures = 0;
  e->successes = 0;
}

bool wd_cycle_requested(const watchdog_engine_t *e) { return e->cycle_requested; }

bool wd_accepts_probes(const watchdog_engine_t *e) {
  if (!e->cfg.enabled) return false;
  return e->state == WD_HEALTHY || e->state == WD_SUSPECT || e->state == WD_RECOVERING;
}

wd_state_t wd_state(const watchdog_engine_t *e) { return e->state; }
uint32_t wd_failures(const watchdog_engine_t *e) { return e->failures; }
uint32_t wd_successes(const watchdog_engine_t *e) { return e->successes; }
uint16_t wd_reboots_in_window(watchdog_engine_t *e, uint32_t now_ms) {
  return rate_limiter_used(&e->limiter, now_ms);
}
bool wd_locked(watchdog_engine_t *e, uint32_t now_ms) {
  return rate_limiter_locked(&e->limiter, now_ms);
}
uint32_t wd_lockout_ends(watchdog_engine_t *e, uint32_t now_ms) {
  return rate_limiter_lockout_ends(&e->limiter, now_ms);
}

uint32_t wd_grace_remaining(const watchdog_engine_t *e, uint32_t now_ms) {
  if (e->state != WD_GRACE) return 0;
  uint32_t elapsed = now_ms - e->grace_start_ms;
  return elapsed >= e->cfg.boot_grace_ms ? 0 : e->cfg.boot_grace_ms - elapsed;
}

const watchdog_config_t *wd_config(const watchdog_engine_t *e) { return &e->cfg; }
