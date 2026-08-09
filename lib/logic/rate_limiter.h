// rate_limiter.h -- sliding-window action budget (power-cycle rate limiting).
#ifndef RATE_LIMITER_H
#define RATE_LIMITER_H

#include <stdbool.h>
#include <stdint.h>

#define RATE_LIMITER_MAX_SLOTS 16u

typedef struct {
  uint32_t slots[RATE_LIMITER_MAX_SLOTS];
  uint16_t count;
  uint16_t max_actions;
  uint32_t window_ms;
} rate_limiter_t;

void rate_limiter_init(rate_limiter_t *r, uint16_t max_actions, uint32_t window_ms);
void rate_limiter_set_limits(rate_limiter_t *r, uint16_t max_actions, uint32_t window_ms);

// True if the action is allowed now; records it when allowed.
bool rate_limiter_allow(rate_limiter_t *r, uint32_t now_ms);
// True when the budget inside the current window is exhausted.
bool rate_limiter_locked(rate_limiter_t *r, uint32_t now_ms);
// Number of recorded actions still inside the window.
uint16_t rate_limiter_used(rate_limiter_t *r, uint32_t now_ms);
// Monotonic time at which the lockout expires (0 while not locked).
uint32_t rate_limiter_lockout_ends(rate_limiter_t *r, uint32_t now_ms);
void rate_limiter_reset(rate_limiter_t *r);

#endif /* RATE_LIMITER_H */
