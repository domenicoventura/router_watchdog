#include "logger.h"

#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stdarg.h>
#include <stdio.h>

static SemaphoreHandle_t g_log_mutex = NULL;
static log_level_t g_level = LOG_LEVEL_INFO;

void logger_init(void) {
  if (g_log_mutex == NULL) g_log_mutex = xSemaphoreCreateMutex();
}

void logger_set_level(log_level_t lvl) { g_level = lvl; }

static const char *level_tag(log_level_t lvl) {
  switch (lvl) {
    case LOG_LEVEL_ERROR: return "E";
    case LOG_LEVEL_WARN: return "W";
    case LOG_LEVEL_INFO: return "I";
    case LOG_LEVEL_DEBUG: return "D";
  }
  return "?";
}

void logger_log(log_level_t lvl, const char *tag, const char *fmt, ...) {
  if ((uint8_t)lvl > (uint8_t)g_level) return;
  if (g_log_mutex != NULL) xSemaphoreTake(g_log_mutex, portMAX_DELAY);

  // ESP-IDF style: "I (7961) tag: message" with ms since boot.
  char line[192];
  int n = snprintf(line, sizeof(line), "%s (%lu) %s: ", level_tag(lvl),
                   (unsigned long)(esp_timer_get_time() / 1000), tag);
  // Clamp so line + n / sizeof(line) - n stay in bounds even for a huge tag.
  if (n < 0) n = 0;
  if ((size_t)n >= sizeof(line)) n = (int)sizeof(line) - 1;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line + n, sizeof(line) - n, fmt, ap);
  va_end(ap);
  puts(line);

  if (g_log_mutex != NULL) xSemaphoreGive(g_log_mutex);
}
