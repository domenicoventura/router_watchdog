#include "button_machine.h"

enum {
  B_STATE_IDLE = 0,
  B_STATE_DEBOUNCE_PRESS,
  B_STATE_PRESSED,
  B_STATE_DEBOUNCE_RELEASE
};

void button_machine_init(button_machine_t *b) {
  b->long_ms = 3000;
  b->very_long_ms = 10000;
  b->max_short_ms = 1000;
  b->debounce_ms = 30;
  b->min_press_ms = 60;
  b->change_ms = 0;
  b->press_ms = 0;
  b->raw_pressed = false;
  b->queued = BTN_NONE;
  b->state = B_STATE_IDLE;
}

void button_machine_set_thresholds(button_machine_t *b, uint32_t long_ms,
                                   uint32_t very_long_ms, uint32_t max_short_ms,
                                   uint32_t debounce_ms, uint32_t min_press_ms) {
  b->long_ms = long_ms;
  b->very_long_ms = very_long_ms;
  b->max_short_ms = max_short_ms;
  b->debounce_ms = debounce_ms;
  b->min_press_ms = min_press_ms;
}

void button_machine_update(button_machine_t *b, bool pressed, uint32_t now_ms) {
  switch (b->state) {
    case B_STATE_IDLE:
      if (pressed) {
        b->raw_pressed = true;
        b->change_ms = now_ms;
        b->state = B_STATE_DEBOUNCE_PRESS;
      }
      break;

    case B_STATE_DEBOUNCE_PRESS:
      if (pressed != b->raw_pressed) {  // noise: restart the debounce window
        b->raw_pressed = pressed;
        b->change_ms = now_ms;
        break;
      }
      if (now_ms - b->change_ms >= b->debounce_ms) {
        if (!b->raw_pressed) {  // settled on released
          b->state = B_STATE_IDLE;
          break;
        }
        b->press_ms = now_ms;
        b->state = B_STATE_PRESSED;
      }
      break;

    case B_STATE_PRESSED:
      if (!pressed) {
        b->raw_pressed = false;
        b->change_ms = now_ms;
        b->state = B_STATE_DEBOUNCE_RELEASE;
      }
      break;

    case B_STATE_DEBOUNCE_RELEASE:
      if (pressed != b->raw_pressed) {  // bounced back to pressed
        b->raw_pressed = pressed;
        b->change_ms = now_ms;
        break;
      }
      if (now_ms - b->change_ms >= b->debounce_ms) {
        if (b->raw_pressed) {  // settled back on pressed: keep counting the hold
          b->state = B_STATE_PRESSED;
          break;
        }
        uint32_t hold = now_ms - b->press_ms;
        button_event_t ev = BTN_NONE;
        if (hold >= b->very_long_ms) {
          ev = BTN_VERY_LONG_PRESS;
        } else if (hold >= b->long_ms) {
          ev = BTN_LONG_PRESS;
        } else if (hold >= b->min_press_ms && hold <= b->max_short_ms) {
          ev = BTN_SHORT_PRESS;
        }
        // Holds between max_short_ms and long_ms are deliberately ignored so a
        // user who presses and hesitates does not trigger an accidental action.
        b->queued = ev;
        b->state = B_STATE_IDLE;
      }
      break;
  }
}

button_event_t button_machine_take_event(button_machine_t *b) {
  button_event_t e = b->queued;
  b->queued = BTN_NONE;
  return e;
}
