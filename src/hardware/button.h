// button.h -- user button input. Active low with internal pull-up;
// level normalization happens here, gestures in the logic button machine.
#ifndef BUTTON_H
#define BUTTON_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  uint8_t gpio;
  bool initialized;
} button_t;

void button_init(button_t *b, uint8_t gpio);
bool button_pressed(button_t *b);  // true while held

#endif /* BUTTON_H */
