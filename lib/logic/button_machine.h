// button_machine.h -- software-debounced button with press-duration gestures.
// Pure state machine driven by the raw GPIO level and monotonic time.
// Gestures fire on release: a button stuck in the held position never fires.
#ifndef BUTTON_MACHINE_H
#define BUTTON_MACHINE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
  BTN_NONE = 0,
  BTN_SHORT_PRESS,     // < 3 s: toggle relay
  BTN_LONG_PRESS,      // >= 3 s: reboot target
  BTN_VERY_LONG_PRESS  // >= 10 s: factory reset
} button_event_t;

typedef struct {
  uint32_t long_ms;
  uint32_t very_long_ms;
  uint32_t max_short_ms;  // presses between max_short and long are ignored
  uint32_t debounce_ms;
  uint32_t min_press_ms;
  uint32_t change_ms;
  uint32_t press_ms;
  bool raw_pressed;
  button_event_t queued;
  int state;  // internal machine state
} button_machine_t;

void button_machine_init(button_machine_t *b);
void button_machine_set_thresholds(button_machine_t *b, uint32_t long_ms,
                                   uint32_t very_long_ms, uint32_t max_short_ms,
                                   uint32_t debounce_ms, uint32_t min_press_ms);

// pressed = true while the button is held (already level-normalized).
void button_machine_update(button_machine_t *b, bool pressed, uint32_t now_ms);
// Consumes a single edge-triggered gesture event.
button_event_t button_machine_take_event(button_machine_t *b);

#endif /* BUTTON_MACHINE_H */
