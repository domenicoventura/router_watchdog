// app_control.h -- application orchestrator (C).
// Owns all state machines and runs the control task. All relay changes flow
// through the command queue -> relay machine -> driver, so no task ever
// writes the GPIO directly.
#ifndef APP_CONTROL_H
#define APP_CONTROL_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_http_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "hardware/button.h"
#include "hardware/led.h"
#include "hardware/relay_driver.h"
#include "button_machine.h"
#include "config_model.h"
#include "event_log.h"
#include "storage/config_store.h"
#include "led_machine.h"
#include "relay_machine.h"
#include "watchdog_engine.h"
#include "network/probe_runner.h"
#include "network/wifi_mgr.h"
#include "security/tls_credentials.h"

typedef enum {
  CMD_RELAY_ON = 1,
  CMD_RELAY_OFF,
  CMD_RELAY_TOGGLE,
  CMD_RELAY_REBOOT,
  CMD_FACTORY_RESET
} app_cmd_t;

typedef struct app_t {
  app_config_t config;
  app_config_t runtime_config;
  event_log_t events;
  watchdog_engine_t engine;
  relay_machine_t relay;
  led_machine_t led_machine;
  button_machine_t btn_machine;
  wifi_mgr_t wifi;
  probe_runner_t probes;
  led_t led_hw;
  button_t btn_hw;
  relay_driver_t relay_drv;
  tls_credentials_t tls;

  QueueHandle_t cmd_queue;
  QueueHandle_t probe_queue;

  bool wd_cycle_active;
  bool manual_reboot_active;
  bool resume_pending;
  uint32_t resume_grace_start_ms;
  bool config_corrupt;
  bool last_sta_connected;
  bool last_ap_active;
  uint32_t wifi_status_check_ms;
  bool have_reboot_record;
  bool last_reboot_was_manual;
  uint32_t last_reboot_uptime_ms;
  uint32_t last_reboot_wall_time;
  uint32_t last_reboot_boot_id;
  bool have_reset_record;
  uint8_t last_reset_kind;
  uint32_t last_reset_uptime_ms;
  uint32_t last_reset_wall_time;
  uint32_t last_reset_boot_id;
  uint32_t boot_id;
  bool rollback_marked;
  bool ota_rolled_back;  // set at boot when the previous OTA image was rolled back
  // The ota_end event captured by app_notify_ota_end(), published with an ack
  // wait by app_flush_events_and_mqtt() just before the reboot. Snapshot so a
  // concurrent event (e.g. STA status) can never displace the publish target.
  bool have_pending_ota_end;
  log_event_t pending_ota_end;
  SemaphoreHandle_t lock;  // guards engine/relay/config access
} app_t;

extern app_t g_app;

void app_begin(app_t *app);
bool app_enqueue(app_t *app, app_cmd_t cmd);
bool app_relay_busy(const app_t *app);
void app_notify_ota_start(app_t *app);
void app_notify_ota_end(app_t *app);
void app_notify_ota_failed(app_t *app, const char *reason);
// Persist the event log now and wait briefly for the newest event's MQTT
// acknowledgement. Called by the OTA handler right before esp_restart() so a
// successful upload is visible in both places even though the device reboots
// immediately after.
void app_flush_events_and_mqtt(app_t *app);
// Stage a graceful ESP32 reset record (OTA / reboot API / factory) just before
// esp_restart(), so the next boot reports an accurate reason + timestamp.
void app_stage_reset(app_t *app, reset_kind_t kind);

// HTTP handlers (dispatched by http_server.c).
esp_err_t app_handle_status(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_get_config(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_post_config(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_relay_on(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_relay_off(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_relay_toggle(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_relay_reboot(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_get_watchdog(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_post_watchdog(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_watchdog_reset(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_events(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_events_clear(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_reboot_device(app_t *app, httpd_req_t *req, const char *body, size_t body_len);
esp_err_t app_handle_factory_reset(app_t *app, httpd_req_t *req, const char *body, size_t body_len);

#endif /* APP_CONTROL_H */
