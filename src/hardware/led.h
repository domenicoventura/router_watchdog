// led.h -- status LED GPIO output (active high).
#ifndef LED_H
#define LED_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  uint8_t gpio;
  bool initialized;
} led_t;

void led_init(led_t *l, uint8_t gpio);
void led_write(led_t *l, bool on);

#endif /* LED_H */
