// led_machine.h -- LED pattern generator. Pure function of time, non-blocking.
#ifndef LED_MACHINE_H
#define LED_MACHINE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
  LED_SOLID_OFF = 0,
  LED_SOLID_ON,
  LED_SLOW_BLINK,    // STA disconnected / provisioning
  LED_FAST_BLINK,    // watchdog recovery in progress
  LED_DOUBLE_BLINK,  // watchdog lockout
  LED_TRIPLE_BLINK   // configuration error
} led_pattern_t;

typedef struct {
  led_pattern_t pattern;
} led_machine_t;

void led_machine_init(led_machine_t *l);
void led_machine_set_pattern(led_machine_t *l, led_pattern_t p);
led_pattern_t led_machine_pattern(const led_machine_t *l);
bool led_machine_output(const led_machine_t *l, uint32_t now_ms);

#endif /* LED_MACHINE_H */
