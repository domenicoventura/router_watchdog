// probe_runner.h -- executes health probes against the configured targets in
// its own task. Every network operation is bounded by the probe timeout.
// Results are pushed to a FreeRTOS queue consumed by the control task.
#ifndef PROBE_RUNNER_H
#define PROBE_RUNNER_H

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "config_model.h"

typedef struct {
  watchdog_config_t cfg;
  SemaphoreHandle_t lock;  // protects cfg against concurrent set_config
  QueueHandle_t result_queue;
  volatile bool allowed;   // control task gates probing
  uint32_t last_cycle_ms;
} probe_runner_t;

void probe_runner_init(probe_runner_t *pr);
void probe_runner_set_config(probe_runner_t *pr, const watchdog_config_t *cfg);
void probe_runner_set_allowed(probe_runner_t *pr, bool allowed);
void probe_runner_set_result_queue(probe_runner_t *pr, QueueHandle_t q);
void probe_runner_task_loop(probe_runner_t *pr);  // FreeRTOS task body

#endif /* PROBE_RUNNER_H */
