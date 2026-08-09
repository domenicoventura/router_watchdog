#include "relay_machine.h"

#include <stddef.h>

void relay_machine_init(relay_machine_t *m) {
  m->driver = NULL;
  m->relay_state = RELAY_OFF;
  m->output_on = false;
  m->phase = REBOOT_IDLE;
  m->phase_start_ms = 0;
  m->settle_start_ms = 0;
  m->power_off_ms = 10000;
  m->settle_ms = 150;
  m->reboot_completed = false;
}

void relay_machine_set_driver(relay_machine_t *m, relay_driver_if_t *driver) {
  m->driver = driver;
}

void relay_machine_set_timings(relay_machine_t *m, uint32_t power_off_ms,
                               uint32_t settle_ms) {
  m->power_off_ms = power_off_ms;
  m->settle_ms = settle_ms;
}

void relay_machine_set_initial(relay_machine_t *m, bool on) {
  m->output_on = on;
  m->relay_state = on ? RELAY_ON : RELAY_OFF;
  if (m->driver != NULL) m->driver->set_output(m->driver, on);
}

static void apply(relay_machine_t *m, bool on, uint32_t now_ms) {
  m->output_on = on;
  m->relay_state = RELAY_TRANSITIONING;
  m->settle_start_ms = now_ms;
  if (m->driver != NULL) m->driver->set_output(m->driver, on);
}

bool relay_machine_set_relay(relay_machine_t *m, bool on, uint32_t now_ms) {
  if (relay_machine_busy(m)) return false;
  if (on == m->output_on) return true;
  apply(m, on, now_ms);
  return true;
}

bool relay_machine_toggle(relay_machine_t *m, uint32_t now_ms) {
  return relay_machine_set_relay(m, !m->output_on, now_ms);
}

bool relay_machine_request_reboot(relay_machine_t *m, uint32_t now_ms) {
  if (relay_machine_busy(m)) return false;
  m->phase = REBOOT_POWER_OFF;
  m->phase_start_ms = now_ms;
  m->reboot_completed = false;
  apply(m, false, now_ms);
  return true;
}

static void finish_cycle(relay_machine_t *m) {
  m->phase = REBOOT_IDLE;
  m->phase_start_ms = 0;
  m->reboot_completed = true;
}

void relay_machine_tick(relay_machine_t *m, uint32_t now_ms) {
  // Settle the relay state after a GPIO change (contact bounce window).
  if (m->relay_state == RELAY_TRANSITIONING &&
      now_ms - m->settle_start_ms >= m->settle_ms) {
    m->relay_state = m->output_on ? RELAY_ON : RELAY_OFF;
  }

  switch (m->phase) {
    case REBOOT_POWER_OFF:
      if (now_ms - m->phase_start_ms >= m->power_off_ms) {
        m->phase = REBOOT_POWER_ON;
        m->phase_start_ms = now_ms;
        apply(m, true, now_ms);
      }
      break;
    case REBOOT_POWER_ON:
      // Brief settle so the contact is stable before reporting completion.
      if (now_ms - m->phase_start_ms >= m->settle_ms) finish_cycle(m);
      break;
    default:
      break;
  }
}

relay_state_t relay_machine_state(const relay_machine_t *m) { return m->relay_state; }
bool relay_machine_output_on(const relay_machine_t *m) { return m->output_on; }
reboot_phase_t relay_machine_phase(const relay_machine_t *m) { return m->phase; }
bool relay_machine_busy(const relay_machine_t *m) { return m->phase != REBOOT_IDLE; }

uint32_t relay_machine_phase_remaining(const relay_machine_t *m, uint32_t now_ms) {
  switch (m->phase) {
    case REBOOT_POWER_OFF: {
      uint32_t el = now_ms - m->phase_start_ms;
      return el >= m->power_off_ms ? 0 : m->power_off_ms - el;
    }
    case REBOOT_POWER_ON: {
      uint32_t el = now_ms - m->phase_start_ms;
      return el >= m->settle_ms ? 0 : m->settle_ms - el;
    }
    default:
      return 0;
  }
}

bool relay_machine_take_completed(relay_machine_t *m) {
  bool v = m->reboot_completed;
  m->reboot_completed = false;
  return v;
}
