// logger.h -- structured serial logging with levels and timestamps (C).
// Thread-safe (mutex around stdout). Never log credentials.
#ifndef LOGGER_H
#define LOGGER_H

#include <stdint.h>

typedef enum {
  LOG_LEVEL_ERROR = 0,
  LOG_LEVEL_WARN,
  LOG_LEVEL_INFO,
  LOG_LEVEL_DEBUG
} log_level_t;

void logger_init(void);
void logger_set_level(log_level_t lvl);
void logger_log(log_level_t lvl, const char *tag, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

#define LOG_E(tag, ...) logger_log(LOG_LEVEL_ERROR, tag, __VA_ARGS__)
#define LOG_W(tag, ...) logger_log(LOG_LEVEL_WARN, tag, __VA_ARGS__)
#define LOG_I(tag, ...) logger_log(LOG_LEVEL_INFO, tag, __VA_ARGS__)
#define LOG_D(tag, ...) logger_log(LOG_LEVEL_DEBUG, tag, __VA_ARGS__)

#endif /* LOGGER_H */
