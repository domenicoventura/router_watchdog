#include "led_machine.h"

void led_machine_init(led_machine_t *l) { l->pattern = LED_SOLID_OFF; }
void led_machine_set_pattern(led_machine_t *l, led_pattern_t p) { l->pattern = p; }
led_pattern_t led_machine_pattern(const led_machine_t *l) { return l->pattern; }

bool led_machine_output(const led_machine_t *l, uint32_t now_ms) {
  switch (l->pattern) {
    case LED_SOLID_OFF:
      return false;
    case LED_SOLID_ON:
      return true;
    case LED_SLOW_BLINK:  // 1 s on / 1 s off
      return (now_ms % 2000) < 1000;
    case LED_FAST_BLINK:  // 200 ms on / 200 ms off
      return (now_ms % 400) < 200;
    case LED_DOUBLE_BLINK: {  // two 150 ms pulses, 200 ms gap, long pause
      uint32_t ph = now_ms % 1700;
      return (ph < 150) || (ph >= 350 && ph < 500);
    }
    case LED_TRIPLE_BLINK: {  // three 120 ms pulses with 150 ms gaps
      uint32_t ph = now_ms % 2200;
      return (ph < 120) || (ph >= 270 && ph < 390) || (ph >= 540 && ph < 660);
    }
  }
  return false;
}
