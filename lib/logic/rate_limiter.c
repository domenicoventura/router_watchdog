#include "rate_limiter.h"

void rate_limiter_init(rate_limiter_t *r, uint16_t max_actions, uint32_t window_ms) {
  r->count = 0;
  r->max_actions = max_actions;
  r->window_ms = window_ms;
}

void rate_limiter_set_limits(rate_limiter_t *r, uint16_t max_actions, uint32_t window_ms) {
  rate_limiter_init(r, max_actions, window_ms);
}

static void prune(rate_limiter_t *r, uint32_t now_ms) {
  uint16_t n = 0;
  for (uint16_t i = 0; i < r->count; i++) {
    // Keep slots whose age is inside the window. Unsigned wrap is safe here.
    if (now_ms - r->slots[i] < r->window_ms) r->slots[n++] = r->slots[i];
  }
  r->count = n;
}

bool rate_limiter_allow(rate_limiter_t *r, uint32_t now_ms) {
  prune(r, now_ms);
  if (r->count >= r->max_actions) return false;
  r->slots[r->count++] = now_ms;
  return true;
}

bool rate_limiter_locked(rate_limiter_t *r, uint32_t now_ms) {
  prune(r, now_ms);
  return r->count >= r->max_actions;
}

uint16_t rate_limiter_used(rate_limiter_t *r, uint32_t now_ms) {
  prune(r, now_ms);
  return r->count;
}

uint32_t rate_limiter_lockout_ends(rate_limiter_t *r, uint32_t now_ms) {
  if (!rate_limiter_locked(r, now_ms)) return 0;
  // The oldest recorded slot leaves the window first.
  return r->slots[0] + r->window_ms;
}

void rate_limiter_reset(rate_limiter_t *r) { r->count = 0; }
