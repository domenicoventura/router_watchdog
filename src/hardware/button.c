#include "button.h"

#include <driver/gpio.h>

void button_init(button_t *b, uint8_t gpio) {
  b->gpio = gpio;
  b->initialized = false;
  gpio_config_t cfg = {0};
  cfg.pin_bit_mask = 1ULL << gpio;
  cfg.mode = GPIO_MODE_INPUT;
  cfg.pull_up_en = GPIO_PULLUP_ENABLE;
  cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
  cfg.intr_type = GPIO_INTR_DISABLE;
  gpio_config(&cfg);
  b->initialized = true;
}

bool button_pressed(button_t *b) {
  if (!b->initialized) return false;
  return gpio_get_level((gpio_num_t)b->gpio) == 0;
}
