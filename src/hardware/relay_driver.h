// relay_driver.h -- physical relay output (GPIO). Active high:
// GPIO high = target powered. Only the relay machine writes through this.
#ifndef RELAY_DRIVER_H
#define RELAY_DRIVER_H

#include <stdbool.h>
#include <stdint.h>

#include "relay_machine.h"

// Concrete driver: embeds the vtable first so it can be cast to
// relay_driver_if_t and handed to the relay machine.
typedef struct {
  relay_driver_if_t iface;  // must be first
  uint8_t gpio;
  bool initialized;
} relay_driver_t;

void relay_driver_init(relay_driver_t *d, uint8_t gpio);

#endif /* RELAY_DRIVER_H */
