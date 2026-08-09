#include "relay_driver.h"

#include <driver/gpio.h>

static void relay_driver_set_output(relay_driver_if_t *self, bool on) {
  relay_driver_t *d = (relay_driver_t *)self;
  if (!d->initialized) return;
  gpio_set_level((gpio_num_t)d->gpio, on ? 1 : 0);
}

void relay_driver_init(relay_driver_t *d, uint8_t gpio) {
  d->iface.set_output = relay_driver_set_output;
  d->gpio = gpio;
  d->initialized = false;

  gpio_config_t cfg = {0};
  cfg.pin_bit_mask = 1ULL << gpio;
  cfg.mode = GPIO_MODE_OUTPUT;
  cfg.pull_up_en = GPIO_PULLUP_DISABLE;
  cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
  cfg.intr_type = GPIO_INTR_DISABLE;
  gpio_config(&cfg);
  gpio_set_level((gpio_num_t)gpio, 0);
  d->initialized = true;
}
