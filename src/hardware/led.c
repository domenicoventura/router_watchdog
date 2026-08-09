#include "led.h"

#include <driver/gpio.h>

void led_init(led_t *l, uint8_t gpio) {
  l->gpio = gpio;
  l->initialized = false;
  gpio_config_t cfg = {0};
  cfg.pin_bit_mask = 1ULL << gpio;
  cfg.mode = GPIO_MODE_OUTPUT;
  cfg.pull_up_en = GPIO_PULLUP_DISABLE;
  cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
  cfg.intr_type = GPIO_INTR_DISABLE;
  gpio_config(&cfg);
  gpio_set_level((gpio_num_t)gpio, 0);
  l->initialized = true;
}

void led_write(led_t *l, bool on) {
  if (!l->initialized) return;
  gpio_set_level((gpio_num_t)l->gpio, on ? 1 : 0);
}
