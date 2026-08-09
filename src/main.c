// main.c -- ESP-IDF entry point. The deterministic boot sequence and the
// control/probe tasks live in app_control.c; this file only wires app_main.
#include "app/app_control.h"

void app_main(void) {
  app_begin(&g_app);
}
