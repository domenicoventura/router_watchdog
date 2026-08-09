// relay_machine.h -- central relay + reboot-cycle state machine (C).
// All relay changes (manual or watchdog) funnel through this module; no other
// code writes the GPIO. Rebooting the target is a non-blocking state machine:
//   Idle -> PowerOff (relay OFF, power_off duration) -> PowerOn (relay ON) -> Idle
#ifndef RELAY_MACHINE_H
#define RELAY_MACHINE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
  RELAY_OFF = 0,
  RELAY_ON,
  RELAY_TRANSITIONING
} relay_state_t;

typedef enum {
  REBOOT_IDLE = 0,   // no cycle in progress
  REBOOT_POWER_OFF,  // relay OFF, waiting out the power_off duration
  REBOOT_POWER_ON    // relay ON again, settling briefly
} reboot_phase_t;

// Abstraction over the physical relay output (GPIO on device, fake in tests).
typedef struct relay_driver_if relay_driver_if_t;
struct relay_driver_if {
  void (*set_output)(relay_driver_if_t *self, bool on);
};

typedef struct {
  relay_driver_if_t *driver;
  relay_state_t relay_state;
  bool output_on;
  reboot_phase_t phase;
  uint32_t phase_start_ms;
  uint32_t settle_start_ms;
  uint32_t power_off_ms;
  uint32_t settle_ms;
  bool reboot_completed;  // edge flag consumed by the app
} relay_machine_t;

void relay_machine_init(relay_machine_t *m);
void relay_machine_set_driver(relay_machine_t *m, relay_driver_if_t *driver);
void relay_machine_set_timings(relay_machine_t *m, uint32_t power_off_ms, uint32_t settle_ms);

// Apply the boot-time state immediately (no settling phase).
void relay_machine_set_initial(relay_machine_t *m, bool on);

// Manual control. Returns false while a reboot cycle is in progress (busy).
bool relay_machine_set_relay(relay_machine_t *m, bool on, uint32_t now_ms);
bool relay_machine_toggle(relay_machine_t *m, uint32_t now_ms);
// Start a target reboot cycle. Returns false when already busy.
bool relay_machine_request_reboot(relay_machine_t *m, uint32_t now_ms);
void relay_machine_tick(relay_machine_t *m, uint32_t now_ms);

relay_state_t relay_machine_state(const relay_machine_t *m);
bool relay_machine_output_on(const relay_machine_t *m);
reboot_phase_t relay_machine_phase(const relay_machine_t *m);
bool relay_machine_busy(const relay_machine_t *m);
uint32_t relay_machine_phase_remaining(const relay_machine_t *m, uint32_t now_ms);
// Edge flag set when a reboot cycle finishes (consumed by the app).
bool relay_machine_take_completed(relay_machine_t *m);

#endif /* RELAY_MACHINE_H */
