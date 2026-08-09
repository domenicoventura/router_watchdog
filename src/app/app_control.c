#include "app_control.h"

#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <esp_system.h>
#include <freertos/task.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "config_json.h"
#include "mqtt_payload.h"
#include "network/http_server.h"
#include "network/mqtt_client.h"
#include "ota_rollback.h"
#include "storage/config_store.h"
#include "storage/event_store.h"
#include "system/esp_identity.h"
#include "system/logger.h"
#include "system/mono_time.h"
#include "system/time_mgr.h"

app_t g_app;

static mqtt_client_t g_mqtt;
// Guards the event ring (and its NVS snapshot) against concurrent access from
// the control task, the HTTP handlers and the OTA upload path.
static SemaphoreHandle_t g_event_lock = NULL;

void app_control_tick(app_t *app);
void factory_reset(app_t *app);

// ---------------------------------------------------------------------------
// tasks
// ---------------------------------------------------------------------------

static void control_task_entry(void *arg) {
  app_t *app = (app_t *)arg;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(10));
    app_control_tick(app);
  }
}

static void probe_task_entry(void *arg) {
  app_t *app = (app_t *)arg;
  probe_runner_task_loop(&app->probes);
}

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------

static void log_event(app_t *app, event_type_t t, const char *msg) {
  log_event_t ev;
  memset(&ev, 0, sizeof(ev));
  if (g_event_lock != NULL) xSemaphoreTake(g_event_lock, portMAX_DELAY);
  event_log_add(&app->events, t, now_ms(), time_mgr_wall(), msg);
  const log_event_t *newest = event_log_newest(&app->events, 0);
  if (newest != NULL) ev = *newest;
  if (g_event_lock != NULL) xSemaphoreGive(g_event_lock);
  event_store_mark_dirty();
  mqtt_client_publish_event(&g_mqtt, &ev);  // best-effort; buffers when offline
}

// Like log_event but only records locally (no immediate MQTT publish). Used
// right before a reboot, where the caller publishes the event itself with an
// acknowledgement wait so it is not sent twice.
static void log_event_local(app_t *app, event_type_t t, const char *msg) {
  if (g_event_lock != NULL) xSemaphoreTake(g_event_lock, portMAX_DELAY);
  event_log_add(&app->events, t, now_ms(), time_mgr_wall(), msg);
  if (g_event_lock != NULL) xSemaphoreGive(g_event_lock);
  event_store_mark_dirty();
}

static void build_runtime_config(app_t *app) {
  app->runtime_config = app->config;
  if (app->runtime_config.ap_ssid[0] == '\0')
    derive_default_ap_ssid(app->runtime_config.ap_ssid, sizeof(app->runtime_config.ap_ssid));
  if (app->runtime_config.ap_password[0] == '\0')
    derive_default_ap_password(app->runtime_config.ap_password, sizeof(app->runtime_config.ap_password));
  if (app->runtime_config.http_password[0] == '\0')
    derive_default_ap_password(app->runtime_config.http_password, sizeof(app->runtime_config.http_password));
}

static void persist_reboot_record(app_t *app, bool manual) {
  config_reboot_record_t record = {
      .kind = manual ? 1u : 2u,
      .uptime_ms = now_ms(),
      .wall_time = time_mgr_wall(),
      .boot_id = app->boot_id,
  };
  app->have_reboot_record = true;
  app->last_reboot_was_manual = manual;
  app->last_reboot_uptime_ms = record.uptime_ms;
  app->last_reboot_wall_time = record.wall_time;
  app->last_reboot_boot_id = record.boot_id;
  if (!config_store_reboot_save(&record)) LOG_W("reset", "reboot record save failed");
}

static uint8_t reset_kind_from_reason(void) {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return RESET_POWER_ON;
    case ESP_RST_EXT: return RESET_EXT;
    case ESP_RST_SW: return RESET_SOFTWARE;
    case ESP_RST_PANIC: return RESET_PANIC;
    case ESP_RST_INT_WDT: return RESET_INT_WDT;
    case ESP_RST_TASK_WDT: return RESET_TASK_WDT;
    case ESP_RST_WDT: return RESET_OTHER_WDT;
    case ESP_RST_DEEPSLEEP: return RESET_DEEPSLEEP;
    case ESP_RST_BROWNOUT: return RESET_BROWNOUT;
    case ESP_RST_SDIO: return RESET_SDIO;
    case ESP_RST_USB: return RESET_USB;
    default: return RESET_UNKNOWN;
  }
}

// Record the ESP32 reboot that ended the previous run. Graceful resets
// (OTA / reboot API / factory reset) stage a record just before esp_restart()
// with an exact uptime + (NTP) timestamp, consumed here. Involuntary resets
// (panic, brownout, wdt) are only observable now, via esp_reset_reason().
static void record_boot_reset(app_t *app) {
  config_reset_record_t rec;
  if (config_store_reset_consume(&rec)) {
    // Staged graceful reset from the previous run: reason + timestamp known.
  } else {
    rec.kind = reset_kind_from_reason();
    rec.uptime_ms = 0;      // crash: previous uptime not recoverable
    rec.wall_time = time_mgr_wall();
    rec.boot_id = 0;        // unknown
  }
  app->have_reset_record = true;
  app->last_reset_kind = rec.kind;
  app->last_reset_uptime_ms = rec.uptime_ms;
  app->last_reset_wall_time = rec.wall_time;
  app->last_reset_boot_id = rec.boot_id;
  if (!config_store_reset_save(&rec)) LOG_W("reset", "reset record save failed");
}

void app_stage_reset(app_t *app, reset_kind_t kind) {
  config_reset_record_t rec = {
      .kind = (uint8_t)kind,
      .uptime_ms = now_ms(),
      .wall_time = time_mgr_wall(),
      .boot_id = app->boot_id,
  };
  if (!config_store_reset_stage(&rec)) LOG_W("reset", "reset stage failed");
}

// Map an ESP-IDF partition state to the host-testable ota_img_state_t.
static ota_img_state_t ota_state_to_model(esp_ota_img_states_t st) {
  switch (st) {
    case ESP_OTA_IMG_NEW: return OTA_IMG_NEW;
    case ESP_OTA_IMG_PENDING_VERIFY: return OTA_IMG_PENDING_VERIFY;
    case ESP_OTA_IMG_VALID: return OTA_IMG_VALID;
    case ESP_OTA_IMG_INVALID: return OTA_IMG_INVALID;
    case ESP_OTA_IMG_ABORTED: return OTA_IMG_ABORTED;
    default: return OTA_IMG_UNDEFINED;
  }
}

// Detect an OTA rollback at boot, using only the image that survived (see
// ota_rollback.h for the decision logic; it is unit-tested on the host).
// Normal boots and serial re-flashes do not match: no crash reset, or the
// other slot is still VALID.
static void detect_ota_rollback(app_t *app) {
  const esp_partition_t *run = esp_ota_get_running_partition();
  if (run == NULL) return;
  if (run->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 &&
      run->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_1) {
    return;  // not an OTA app image
  }

  esp_ota_img_states_t state;
  if (esp_ota_get_state_partition(run, &state) != ESP_OK) return;
  ota_img_state_t running_state = ota_state_to_model(state);

  esp_reset_reason_t reason = esp_reset_reason();
  bool previous_reset_was_crash =
      reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT ||
      reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT;

  esp_partition_subtype_t other_sub =
      run->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0
          ? ESP_PARTITION_SUBTYPE_APP_OTA_1
          : ESP_PARTITION_SUBTYPE_APP_OTA_0;
  const esp_partition_t *other =
      esp_partition_find_first(ESP_PARTITION_TYPE_APP, other_sub, NULL);
  ota_img_state_t other_state = OTA_IMG_UNDEFINED;
  if (other != NULL && esp_ota_get_state_partition(other, &state) == ESP_OK) {
    other_state = ota_state_to_model(state);
  }

  app->ota_rolled_back =
      ota_rollback_detect(running_state, previous_reset_was_crash, other_state);
}

static void apply_boot_policy(app_t *app) {
  bool on = true;
  switch (app->config.boot_policy) {
    case BOOT_POLICY_ALWAYS_ON:
      on = true;
      break;
    case BOOT_POLICY_ALWAYS_OFF:
      on = false;
      break;
    case BOOT_POLICY_RESTORE_LAST: {
      bool ok = false;
      bool last = config_store_relay_last(&ok);
      on = ok ? last : true;  // never persisted -> default ON
      break;
    }
  }
  relay_machine_set_initial(&app->relay, on);
  LOG_I("relay", "boot policy %s -> relay %s", boot_policy_to_str(app->config.boot_policy),
        on ? "ON" : "OFF");
}

// ---------------------------------------------------------------------------
// boot sequence (deterministic, per spec)
// ---------------------------------------------------------------------------

void app_begin(app_t *app) {
  memset(app, 0, sizeof(*app));
  app->lock = xSemaphoreCreateMutex();
  if (g_event_lock == NULL) g_event_lock = xSemaphoreCreateMutex();

  logger_init();
  app->boot_id = esp_random();
  LOG_I("boot", "Network Recovery Plug v%s", FW_VERSION);
  LOG_I("boot", "reset reason: %s", reset_reason_str());

  // 2. NVS / config
  config_store_init();
  detect_ota_rollback(app);
  bool corrupt = false;
  config_store_load(&app->config, &corrupt);
  app->config_corrupt = corrupt;
  config_reboot_record_t previous_reboot;
  if (config_store_reboot_load(&previous_reboot)) {
    app->have_reboot_record = true;
    app->last_reboot_was_manual = previous_reboot.kind == 1u;
    app->last_reboot_uptime_ms = previous_reboot.uptime_ms;
    app->last_reboot_wall_time = previous_reboot.wall_time;
    app->last_reboot_boot_id = previous_reboot.boot_id;
  }
  record_boot_reset(app);
  mqtt_client_init(&g_mqtt);
  mqtt_client_set_config(&g_mqtt, &app->config.mqtt);
  bool derived_pwd = (app->config.ap_password[0] == '\0');
  build_runtime_config(app);
  LOG_I("ap", "SoftAP provisioning: SSID=\"%s\"", app->runtime_config.ap_ssid);
  if (derived_pwd) {
    LOG_I("ap", "default AP/HTTPS password (derived): \"%s\"",
          app->runtime_config.ap_password);
  }
  if (corrupt) {
    LOG_E("cfg", "config corrupted -> defaults + provisioning mode");
  } else {
    LOG_I("cfg", "config loaded (version %lu)", (unsigned long)app->config.config_version);
  }

  // 3-6. GPIO
  relay_driver_init(&app->relay_drv, RELAY_GPIO);
  led_init(&app->led_hw, LED_GPIO);
  button_init(&app->btn_hw, BUTTON_GPIO);
  relay_machine_init(&app->relay);
  relay_machine_set_driver(&app->relay, (relay_driver_if_t *)&app->relay_drv);
  relay_machine_set_timings(&app->relay, app->config.watchdog.power_off_ms, RELAY_SETTLE_MS);
  led_machine_init(&app->led_machine);
  button_machine_init(&app->btn_machine);
  button_machine_set_thresholds(&app->btn_machine, 3000, 10000, 1000, 30, 60);

  // event log
  event_log_init(&app->events);
  event_store_init();
  event_store_restore(&app->events);
  if (corrupt) log_event(app, EVT_CONFIG_ERROR, "corrupt config reset to defaults");
  if (app->ota_rolled_back) {
    log_event(app, EVT_OTA_FAILED, "rollback to previous firmware");
  }

  // 7. SoftAP / STA
  wifi_mgr_init(&app->wifi);
  wifi_mgr_apply_config(&app->wifi, &app->runtime_config);

  // 8. HTTPS server
  if (tls_credentials_load_or_generate(&app->tls) != ESP_OK) {
    LOG_E("https", "TLS credentials unavailable; HTTPS server not started");
    app->config_corrupt = true;
  } else {
    http_server_set_auth(http_server_get(), app->runtime_config.http_user,
                         app->runtime_config.http_password);
    http_server_init(http_server_get(), app, &app->tls);
    if (!http_server_get()->tls_ready) {
      LOG_E("https", "HTTPS server failed to start");
      app->config_corrupt = true;
    }
  }

  // 9. NTP (cosmetic only)
  time_mgr_init();

  // 10. watchdog engine
  wd_init(&app->engine);
  wd_set_config(&app->engine, &app->config.watchdog);

  // 11. relay boot policy
  apply_boot_policy(app);

  // queues & tasks
  app->cmd_queue = xQueueCreate(8, sizeof(uint8_t));
  app->probe_queue = xQueueCreate(4, sizeof(bool));
  probe_runner_init(&app->probes);
  probe_runner_set_result_queue(&app->probes, app->probe_queue);
  probe_runner_set_config(&app->probes, &app->config.watchdog);

  xTaskCreate(control_task_entry, "control", CONTROL_TASK_STACK, app, CONTROL_TASK_PRIO,
              NULL);
  xTaskCreate(probe_task_entry, "probes", PROBE_TASK_STACK, app, PROBE_TASK_PRIO, NULL);

  log_event(app, EVT_BOOT, "boot complete");
  LOG_I("boot", "boot sequence complete, entering operational state");
}

// ---------------------------------------------------------------------------
// control task
// ---------------------------------------------------------------------------

static void update_led(app_t *app, uint32_t now) {
  led_pattern_t p;
  wd_state_t st = wd_state(&app->engine);
  if (app->config_corrupt) {
    p = LED_TRIPLE_BLINK;
  } else if (st == WD_LOCKOUT) {
    p = LED_DOUBLE_BLINK;
  } else if (app->wd_cycle_active || st == WD_CYCLE_ACTIVE || st == WD_GRACE ||
             st == WD_RECOVERING) {
    p = LED_FAST_BLINK;
  } else if (!wifi_mgr_sta_connected(&app->wifi) || !app->config.wifi_enabled) {
    p = LED_SLOW_BLINK;  // provisioning / STA down
  } else if (!relay_machine_output_on(&app->relay)) {
    p = LED_SOLID_OFF;
  } else {
    p = LED_SOLID_ON;
  }
  if (p != led_machine_pattern(&app->led_machine)) led_machine_set_pattern(&app->led_machine, p);
  led_write(&app->led_hw, led_machine_output(&app->led_machine, now));
}

static void run_command(app_t *app, app_cmd_t cmd) {
  const uint32_t now = now_ms();
  switch (cmd) {
    case CMD_RELAY_ON:
      if (!relay_machine_set_relay(&app->relay, true, now)) {
        LOG_W("cmd", "relay ON rejected (busy)");
        return;
      }
      log_event(app, EVT_RELAY_ON, "manual on");
      if (wd_state(&app->engine) == WD_PAUSED) {
        app->resume_pending = true;
        app->resume_grace_start_ms = now;
      }
      break;
    case CMD_RELAY_OFF:
      if (!relay_machine_set_relay(&app->relay, false, now)) {
        LOG_W("cmd", "relay OFF rejected (busy)");
        return;
      }
      log_event(app, EVT_RELAY_OFF, "manual off");
      wd_pause(&app->engine, now);  // never let the watchdog fight a manual OFF
      app->resume_pending = false;
      log_event(app, EVT_WATCHDOG_PAUSED, "watchdog paused (relay off)");
      break;
    case CMD_RELAY_TOGGLE: {
      bool on = !relay_machine_output_on(&app->relay);
      if (!relay_machine_set_relay(&app->relay, on, now)) {
        LOG_W("cmd", "toggle rejected (busy)");
        return;
      }
      log_event(app, on ? EVT_RELAY_ON : EVT_RELAY_OFF, "manual toggle");
      if (on) {
        if (wd_state(&app->engine) == WD_PAUSED) {
          app->resume_pending = true;
          app->resume_grace_start_ms = now;
        }
      } else {
        wd_pause(&app->engine, now);
        app->resume_pending = false;
        log_event(app, EVT_WATCHDOG_PAUSED, "watchdog paused (relay off)");
      }
      break;
    }
    case CMD_RELAY_REBOOT:
      if (relay_machine_busy(&app->relay)) {
        LOG_W("cmd", "manual reboot rejected (cycle in progress)");
        return;
      }
      if (!relay_machine_request_reboot(&app->relay, now)) return;
      wd_pause(&app->engine, now);
      app->manual_reboot_active = true;
      persist_reboot_record(app, true);
      log_event(app, EVT_MANUAL_REBOOT, "manual reboot");
      LOG_I("cmd", "manual reboot started");
      break;
    case CMD_FACTORY_RESET:
      factory_reset(app);
      break;
  }
}

void app_control_tick(app_t *app) {
  const uint32_t now = now_ms();

  // --- button ---
  button_machine_update(&app->btn_machine, button_pressed(&app->btn_hw), now);
  button_event_t ev = button_machine_take_event(&app->btn_machine);
  if (ev != BTN_NONE) {
    if (ev == BTN_SHORT_PRESS) {
      LOG_I("btn", "short press -> toggle relay");
      log_event(app, EVT_BUTTON_PRESS, "short press");
      run_command(app, CMD_RELAY_TOGGLE);
    } else if (ev == BTN_LONG_PRESS) {
      LOG_I("btn", "long press -> reboot target");
      log_event(app, EVT_BUTTON_PRESS, "long press");
      run_command(app, CMD_RELAY_REBOOT);
    } else if (ev == BTN_VERY_LONG_PRESS) {
      LOG_W("btn", "very long press -> factory reset");
      run_command(app, CMD_FACTORY_RESET);
    }
  }

  // --- command queue (HTTP + button) ---
  // run_command mutates relay/engine state; the HTTP handlers touch the same
  // state under `lock`, so commands run with the lock held too.
  uint8_t cmd;
  while (xQueueReceive(app->cmd_queue, &cmd, 0) == pdTRUE) {
    if (app->lock != NULL) xSemaphoreTake(app->lock, portMAX_DELAY);
    run_command(app, (app_cmd_t)cmd);
    if (app->lock != NULL) xSemaphoreGive(app->lock);
  }

  if (app->lock != NULL) xSemaphoreTake(app->lock, portMAX_DELAY);

  // --- relay machine ---
  relay_machine_tick(&app->relay, now);

  // persist last state on settle, but never inside a reboot cycle
  if (relay_machine_state(&app->relay) == RELAY_ON ||
      relay_machine_state(&app->relay) == RELAY_OFF) {
    if (relay_machine_phase(&app->relay) == REBOOT_IDLE) {
      config_store_set_relay_last(relay_machine_output_on(&app->relay));
    }
  }

  // --- reboot cycle completion (manual or watchdog) ---
  if (relay_machine_take_completed(&app->relay)) {
    if (app->wd_cycle_active) {
      app->wd_cycle_active = false;
      wd_power_on_completed(&app->engine, now);
      log_event(app, EVT_WATCHDOG_RECOVERY, "power restored, grace period");
      LOG_I("wd", "cycle done, power restored, boot grace");
    } else if (app->manual_reboot_active) {
      app->manual_reboot_active = false;
      app->resume_pending = true;
      app->resume_grace_start_ms = now;
      LOG_I("wd", "manual reboot done, watchdog resumes after grace");
    }
  }

  // --- resume watchdog after manual grace ---
  if (app->resume_pending &&
      now - app->resume_grace_start_ms >= app->config.watchdog.boot_grace_ms) {
    app->resume_pending = false;
    wd_resume(&app->engine, now);
    log_event(app, EVT_WATCHDOG_RESUMED, "watchdog monitoring resumed");
    LOG_I("wd", "watchdog monitoring resumed");
  }

  // --- watchdog engine ---
  wd_tick(&app->engine, now);

  bool ok;
  while (xQueueReceive(app->probe_queue, &ok, 0) == pdTRUE) {
    wd_state_t before = wd_state(&app->engine);
    wd_probe_cycle(&app->engine, ok, now);
    wd_state_t after = wd_state(&app->engine);
    if (before == WD_RECOVERING && after == WD_HEALTHY)
      log_event(app, EVT_WATCHDOG_RECOVERED, "network recovered");
    if (after == WD_LOCKOUT && before != WD_LOCKOUT)
      log_event(app, EVT_WATCHDOG_LOCKOUT, "watchdog rate limit exhausted");
    if (before == WD_RECOVERING && after == WD_CYCLE_ACTIVE)
      log_event(app, EVT_WATCHDOG_RECOVERY_FAILED, "recovery failed, retrying");
  }

  // consume a requested power cycle
  if (wd_cycle_requested(&app->engine) && !relay_machine_busy(&app->relay)) {
    wd_power_cycle_started(&app->engine, now);
    if (relay_machine_request_reboot(&app->relay, now)) {
      app->wd_cycle_active = true;
      persist_reboot_record(app, false);
      log_event(app, EVT_WATCHDOG_FAILURE, "watchdog triggered power cycle");
      LOG_W("wd", "power cycle triggered by watchdog");
    } else {
      wd_reset_counters(&app->engine, now);  // could not start; avoid a busy loop
    }
  }

  // --- probes gating ---
  bool maintenance = http_server_maintenance(http_server_get());
  probe_runner_set_allowed(&app->probes, !maintenance && wd_accepts_probes(&app->engine));

  // --- LED ---
  // Inside the lock: reads engine state (written here) and config_corrupt
  // (written by the HTTP handlers under the same lock).
  update_led(app, now);

  if (app->lock != NULL) xSemaphoreGive(app->lock);

  // --- wifi status events (once per second) ---
  wifi_mgr_tick(&app->wifi);
  if (now - app->wifi_status_check_ms >= 1000) {
    app->wifi_status_check_ms = now;
    bool sc = wifi_mgr_sta_connected(&app->wifi);
    bool ac = wifi_mgr_ap_active(&app->wifi);
    char sta_ip[16];
    wifi_mgr_sta_ip(&app->wifi, sta_ip, sizeof(sta_ip));
    if (sc && !app->last_sta_connected) {
      log_event(app, EVT_STA_CONNECTED, sta_ip[0] != '\0' ? sta_ip : "connected");
    }
    if (!sc && app->last_sta_connected) {
      log_event(app, EVT_STA_DISCONNECTED, "");
      mqtt_client_stop(&g_mqtt);
    }
    // Start MQTT only once the STA actually has an IP: launching it on the raw
    // association fire a connect before DNS/IP are ready (wasted WARN). The
    // client start is idempotent, so this is safe to call every tick.
    if (sc && sta_ip[0] != '\0') mqtt_client_start(&g_mqtt);
    // Opportunistically flush the offline buffer while the link is up.
    mqtt_client_tick(&g_mqtt);
    if (ac && !app->last_ap_active) log_event(app, EVT_AP_STARTED, "SoftAP started");
    app->last_sta_connected = sc;
    app->last_ap_active = ac;
  }

  // --- debounced storage flushes ---
  config_store_tick();
  if (g_event_lock != NULL) xSemaphoreTake(g_event_lock, portMAX_DELAY);
  event_store_tick(&app->events);
  if (g_event_lock != NULL) xSemaphoreGive(g_event_lock);

  // --- make the current OTA slot permanent after stable uptime ---
  if (!app->rollback_marked && http_server_get()->tls_ready && now_ms() > 60000) {
    if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) app->rollback_marked = true;
  }
}

// ---------------------------------------------------------------------------
// commands
// ---------------------------------------------------------------------------

bool app_enqueue(app_t *app, app_cmd_t cmd) {
  if (app == NULL || app->cmd_queue == NULL) return false;  // queue OOM at boot
  uint8_t c = (uint8_t)cmd;
  return xQueueSend(app->cmd_queue, &c, 0) == pdTRUE;
}

bool app_relay_busy(const app_t *app) { return relay_machine_busy(&app->relay); }

void app_notify_ota_start(app_t *app) {
  log_event(app, EVT_OTA_START, "firmware upload started");
}

void app_notify_ota_end(app_t *app) {
  // Local only: the caller (ota_handler) immediately follows up with
  // app_flush_events_and_mqtt(), which publishes this event once and waits
  // for the broker acknowledgement before the reboot.
  log_event_local(app, EVT_OTA_END, "firmware upload finished");
  // Snapshot the event so the pre-reboot publish targets exactly this event,
  // even if the control task logs something else in between.
  if (g_event_lock != NULL) xSemaphoreTake(g_event_lock, portMAX_DELAY);
  const log_event_t *newest = event_log_newest(&app->events, 0);
  if (newest != NULL) {
    app->pending_ota_end = *newest;
    app->have_pending_ota_end = true;
  }
  if (g_event_lock != NULL) xSemaphoreGive(g_event_lock);
}

void app_notify_ota_failed(app_t *app, const char *reason) {
  log_event(app, EVT_OTA_FAILED, reason != NULL ? reason : "upload failed");
}

void app_flush_events_and_mqtt(app_t *app) {
  log_event_t ev;
  memset(&ev, 0, sizeof(ev));
  bool have = false;
  if (g_event_lock != NULL) xSemaphoreTake(g_event_lock, portMAX_DELAY);
  // Persist the newest events (includes the ota_end just logged) right now.
  bool flushed = event_store_flush(&app->events);
  if (app->have_pending_ota_end) {
    ev = app->pending_ota_end;
    have = true;
    app->have_pending_ota_end = false;
  } else {
    const log_event_t *newest = event_log_newest(&app->events, 0);
    if (newest != NULL) {
      ev = *newest;
      have = true;
    }
  }
  if (g_event_lock != NULL) xSemaphoreGive(g_event_lock);

  if (!flushed) LOG_W("reset", "event log flush before reboot failed");
  // Publish the ota_end event and give the broker a moment to acknowledge it
  // before the reboot kills the connection. This is the only publish of that
  // event (app_notify_ota_end logged it locally only), so no duplicates.
  // Offline: buffers and returns immediately.
  if (have) {
    mqtt_client_publish_event_wait(&g_mqtt, &ev, MQTT_OTA_PUBLISH_TIMEOUT_MS);
  }
}

// ---------------------------------------------------------------------------
// factory reset
// ---------------------------------------------------------------------------

// Reset the shared application state to factory defaults. The caller must hold
// app->lock: the control task holds it while dispatching the button command,
// the HTTP handler takes it explicitly. This keeps the mutation of
// config/relay/engine atomic against a concurrently running control tick.
static void factory_reset_apply(app_t *app) {
  config_defaults(&app->config);
  build_runtime_config(app);
  app->config_corrupt = false;
  relay_machine_set_initial(&app->relay, true);  // safe, predictable state
  wd_reset(&app->engine);
}

void factory_reset(app_t *app) {
  LOG_W("reset", "factory reset requested");
  log_event(app, EVT_FACTORY_RESET, "factory reset");
  // Stage the ESP32 reset record *before* wiping NVS, so the next boot reports
  // factory as the reason.
  config_reset_record_t rec = {
      .kind = (uint8_t)RESET_FACTORY,
      .uptime_ms = now_ms(),
      .wall_time = time_mgr_wall(),
      .boot_id = app->boot_id,
  };
  config_store_reset_stage(&rec);
  if (g_event_lock != NULL) xSemaphoreTake(g_event_lock, portMAX_DELAY);
  event_store_tick(&app->events);  // best-effort persist before wiping
  if (g_event_lock != NULL) xSemaphoreGive(g_event_lock);

  if (!config_store_factory_reset()) LOG_E("reset", "factory reset persistence failed");
  // nvs_erase_all() just wiped the staged record above, so re-stage it now;
  // otherwise the next boot reports RESET_SOFTWARE instead of factory.
  config_store_reset_stage(&rec);
  // The caller holds app->lock (command dispatch in the control task, or the
  // HTTP handler below). Do not re-take it here: app->lock is a plain (non-
  // recursive) mutex, so taking it twice from the same task would deadlock.
  factory_reset_apply(app);
  vTaskDelay(pdMS_TO_TICKS(100));
  esp_restart();
}

// ---------------------------------------------------------------------------
// HTTPS handlers
// ---------------------------------------------------------------------------

// Snapshot the MQTT client state under its lock: the fields are written by the
// mqtt task (event handler) and the HTTP handlers, never by us while we read.
typedef struct {
  bool enabled;
  bool connected;
  char host[128];
  uint16_t port;
  char topic[96];
  bool tls;
} mqtt_status_t;

static void mqtt_status_snapshot(mqtt_status_t *out) {
  memset(out, 0, sizeof(*out));
  if (g_mqtt.lock != NULL) xSemaphoreTake(g_mqtt.lock, portMAX_DELAY);
  out->enabled = g_mqtt.enabled;
  out->connected = g_mqtt.connected;
  snprintf(out->host, sizeof(out->host), "%s", g_mqtt.host);
  out->port = g_mqtt.port;
  snprintf(out->topic, sizeof(out->topic), "%s", g_mqtt.topic);
  out->tls = g_mqtt.tls;
  if (g_mqtt.lock != NULL) xSemaphoreGive(g_mqtt.lock);
}

static esp_err_t respond_json(httpd_req_t *req, int code, cJSON *obj) {
  char *s = cJSON_PrintUnformatted(obj);
  cJSON_Delete(obj);
  if (s == NULL) return http_respond(req, 500, "application/json", "{}");
  esp_err_t r = http_respond(req, code, "application/json", s);
  cJSON_free(s);
  return r;
}

static esp_err_t respond_error_json(httpd_req_t *req, int code, const char *msg) {
  cJSON *obj = cJSON_CreateObject();
  cJSON_AddStringToObject(obj, "error", msg);
  return respond_json(req, code, obj);
}

esp_err_t app_handle_status(app_t *app, httpd_req_t *req, const char *body,
                            size_t body_len) {
  (void)body;
  (void)body_len;
  uint32_t now = now_ms();

  if (app->lock != NULL) xSemaphoreTake(app->lock, portMAX_DELAY);

  cJSON *root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "device_name", app->config.device_name);
  cJSON_AddStringToObject(root, "version", FW_VERSION);
  cJSON_AddNumberToObject(root, "uptime", now / 1000);
  cJSON_AddStringToObject(root, "reset_reason", reset_reason_str());
  cJSON_AddStringToObject(root, "boot_policy", boot_policy_to_str(app->config.boot_policy));
  cJSON_AddBoolToObject(root, "config_valid", !app->config_corrupt);

  cJSON_AddStringToObject(root, "relay",
                          relay_machine_output_on(&app->relay) ? "on" : "off");
  const char *rs = "off";
  switch (relay_machine_state(&app->relay)) {
    case RELAY_ON: rs = "on"; break;
    case RELAY_OFF: rs = "off"; break;
    case RELAY_TRANSITIONING: rs = "transitioning"; break;
  }
  cJSON_AddStringToObject(root, "relay_state", rs);
  cJSON_AddBoolToObject(root, "relay_busy", relay_machine_busy(&app->relay));

  cJSON *reboot = cJSON_AddObjectToObject(root, "reboot");
  cJSON_AddBoolToObject(reboot, "active", relay_machine_busy(&app->relay));
  const char *rp = "idle";
  if (relay_machine_phase(&app->relay) == REBOOT_POWER_OFF) rp = "power_off";
  if (relay_machine_phase(&app->relay) == REBOOT_POWER_ON) rp = "power_on";
  cJSON_AddStringToObject(reboot, "phase", rp);
  cJSON_AddNumberToObject(reboot, "remaining_ms", relay_machine_phase_remaining(&app->relay, now));
  cJSON_AddNumberToObject(reboot, "total_ms",
                          relay_machine_phase(&app->relay) == REBOOT_POWER_OFF
                              ? app->config.watchdog.power_off_ms
                              : RELAY_SETTLE_MS);

  cJSON *wifi = cJSON_AddObjectToObject(root, "wifi");
  cJSON_AddBoolToObject(wifi, "sta_connected", wifi_mgr_sta_connected(&app->wifi));
  cJSON_AddBoolToObject(wifi, "ap_active", wifi_mgr_ap_active(&app->wifi));
  cJSON_AddNumberToObject(wifi, "rssi", wifi_mgr_rssi(&app->wifi));
  char sta_ip[16];
  wifi_mgr_sta_ip(&app->wifi, sta_ip, sizeof(sta_ip));
  cJSON_AddStringToObject(wifi, "sta_ip", sta_ip);
  cJSON_AddStringToObject(wifi, "ap_ip", "192.168.4.1");

  mqtt_status_t mq;
  mqtt_status_snapshot(&mq);
  cJSON *mqj = cJSON_AddObjectToObject(root, "mqtt");
  cJSON_AddBoolToObject(mqj, "enabled", mq.enabled);
  cJSON_AddBoolToObject(mqj, "connected", mq.connected);
  cJSON_AddStringToObject(mqj, "host", mq.host);
  cJSON_AddNumberToObject(mqj, "port", mq.port);
  char topic[128];
  snprintf(topic, sizeof(topic), "%s/event", mq.topic[0] ? mq.topic : "plug");
  cJSON_AddStringToObject(mqj, "event_topic", topic);
  cJSON_AddBoolToObject(mqj, "tls", mq.tls);

  cJSON *wd = cJSON_AddObjectToObject(root, "watchdog");
  const watchdog_config_t *wc = wd_config(&app->engine);
  cJSON_AddBoolToObject(wd, "enabled", wc->enabled);
  // WD_PAUSED covers two meanings: a reboot/grace in progress (transient,
  // shows as "standby") and a manual relay OFF (intentional, shows as "paused").
  const bool wd_rebooting = app->manual_reboot_active || app->wd_cycle_active ||
                            app->resume_pending;
  const char *wdstate = wd_state_to_str(wd_state(&app->engine));
  if (wd_state(&app->engine) == WD_PAUSED && wd_rebooting) wdstate = "standby";
  cJSON_AddStringToObject(wd, "state", wdstate);
  cJSON_AddStringToObject(wd, "mode", wc->mode_all ? "all" : "any");
  cJSON_AddNumberToObject(wd, "failures", wd_failures(&app->engine));
  cJSON_AddNumberToObject(wd, "successes", wd_successes(&app->engine));
  cJSON_AddNumberToObject(wd, "reboots", wd_reboots_in_window(&app->engine, now));
  cJSON_AddNumberToObject(wd, "max_reboots", wc->max_reboots);
  cJSON_AddBoolToObject(wd, "locked", wd_locked(&app->engine, now));
  cJSON_AddNumberToObject(wd, "lockout_ends_ms", wd_lockout_ends(&app->engine, now));
  cJSON_AddBoolToObject(wd, "paused", wd_state(&app->engine) == WD_PAUSED);
  cJSON_AddNumberToObject(wd, "grace_remaining_ms", wd_grace_remaining(&app->engine, now));
  cJSON_AddNumberToObject(wd, "probe_count", wc->probe_count);

  cJSON *last = cJSON_AddObjectToObject(root, "last_reboot");
  if (app->have_reboot_record) {
    cJSON_AddStringToObject(last, "kind", app->last_reboot_was_manual ? "manual" : "watchdog");
    cJSON_AddNumberToObject(last, "previous_uptime", app->last_reboot_uptime_ms / 1000);
    cJSON_AddNumberToObject(last, "wall_time", app->last_reboot_wall_time);
    cJSON_AddNumberToObject(last, "boot_id", app->last_reboot_boot_id);
    cJSON_AddBoolToObject(last, "same_boot", app->last_reboot_boot_id == app->boot_id);
  } else {
    cJSON_AddStringToObject(last, "kind", "none");
    cJSON_AddNumberToObject(last, "previous_uptime", 0);
    cJSON_AddNumberToObject(last, "wall_time", 0);
    cJSON_AddNumberToObject(last, "boot_id", 0);
    cJSON_AddBoolToObject(last, "same_boot", false);
  }

  // Last ESP32 reset (the chip restarted), distinct from the relay power-cycle
  // above. reason from stage (OTA/API/factory) or esp_reset_reason(); wall_time
  // is a real NTP timestamp when synced, else 0.
  cJSON *lres = cJSON_AddObjectToObject(root, "last_reset");
  if (app->have_reset_record) {
    cJSON_AddStringToObject(lres, "reason", reset_kind_to_str(app->last_reset_kind));
    cJSON_AddNumberToObject(lres, "uptime", app->last_reset_uptime_ms / 1000);
    cJSON_AddNumberToObject(lres, "wall_time", app->last_reset_wall_time);
    cJSON_AddNumberToObject(lres, "boot_id", app->last_reset_boot_id);
    cJSON_AddBoolToObject(lres, "known", true);
  } else {
    cJSON_AddStringToObject(lres, "reason", "none");
    cJSON_AddNumberToObject(lres, "uptime", 0);
    cJSON_AddNumberToObject(lres, "wall_time", 0);
    cJSON_AddNumberToObject(lres, "boot_id", 0);
    cJSON_AddBoolToObject(lres, "known", false);
  }

  // OTA: which slot is running and its verification state (rollback support).
  cJSON *ota = cJSON_AddObjectToObject(root, "ota");
  const esp_partition_t *run = esp_ota_get_running_partition();
  cJSON_AddStringToObject(ota, "slot", run != NULL ? run->label : "unknown");
  esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
  if (run != NULL && esp_ota_get_state_partition(run, &ota_state) == ESP_OK) {
    const char *state = "undefined";
    switch (ota_state) {
      case ESP_OTA_IMG_NEW: state = "new"; break;
      case ESP_OTA_IMG_PENDING_VERIFY: state = "pending_verify"; break;
      case ESP_OTA_IMG_VALID: state = "valid"; break;
      case ESP_OTA_IMG_INVALID: state = "invalid"; break;
      case ESP_OTA_IMG_ABORTED: state = "aborted"; break;
      default: break;
    }
    cJSON_AddStringToObject(ota, "state", state);
  } else {
    cJSON_AddStringToObject(ota, "state", "undefined");
  }

  if (app->lock != NULL) xSemaphoreGive(app->lock);
  return respond_json(req, 200, root);
}

esp_err_t app_handle_get_config(app_t *app, httpd_req_t *req, const char *body,
                                size_t body_len) {
  (void)body;
  (void)body_len;
  app_config_t snapshot;
  if (app->lock != NULL) xSemaphoreTake(app->lock, portMAX_DELAY);
  snapshot = app->config;
  if (app->lock != NULL) xSemaphoreGive(app->lock);
  cJSON *root = config_to_public_json(&snapshot);
  if (root == NULL) return respond_error_json(req, 500, "out of memory");
  return respond_json(req, 200, root);
}

esp_err_t app_handle_post_config(app_t *app, httpd_req_t *req, const char *body,
                                 size_t body_len) {
  cJSON *doc = cJSON_ParseWithLength(body, body_len);
  if (doc == NULL || !cJSON_IsObject(doc)) {
    if (doc != NULL) cJSON_Delete(doc);
    return respond_error_json(req, 400, "invalid JSON object");
  }

  char err[96] = {0};
  app_config_t candidate;
  if (app->lock != NULL) xSemaphoreTake(app->lock, portMAX_DELAY);
  candidate = app->config;
  bool ok = config_from_json(doc, &candidate, err, sizeof(err));
  if (ok) ok = config_validate(&candidate, err, sizeof(err));
  cJSON_Delete(doc);
  if (!ok) {
    if (app->lock != NULL) xSemaphoreGive(app->lock);
    return respond_error_json(req, 400, err[0] ? err : "invalid config");
  }
  if (!config_store_save(&candidate)) {
    if (app->lock != NULL) xSemaphoreGive(app->lock);
    return respond_error_json(req, 500, "config persistence failed");
  }

  app->config = candidate;
  build_runtime_config(app);
  app->config_corrupt = false;
  wifi_mgr_apply_config(&app->wifi, &app->runtime_config);
  // set_config tears down any client running under the old broker/topic and
  // clears events buffered for it; start again only once STA has an IP.
  mqtt_client_set_config(&g_mqtt, &app->config.mqtt);
  char sta_ip[16];
  wifi_mgr_sta_ip(&app->wifi, sta_ip, sizeof(sta_ip));
  if (wifi_mgr_sta_connected(&app->wifi) && sta_ip[0] != '\0') mqtt_client_start(&g_mqtt);
  wd_set_config(&app->engine, &app->config.watchdog);
  probe_runner_set_config(&app->probes, &app->config.watchdog);
  relay_machine_set_timings(&app->relay, app->config.watchdog.power_off_ms, RELAY_SETTLE_MS);
  http_server_set_auth(http_server_get(), app->runtime_config.http_user,
                       app->runtime_config.http_password);
  if (app->lock != NULL) xSemaphoreGive(app->lock);

  log_event(app, EVT_CONFIG_CHANGED, "config saved");
  LOG_I("cfg", "config applied");
  cJSON *okj = cJSON_CreateObject();
  cJSON_AddBoolToObject(okj, "ok", true);
  return respond_json(req, 200, okj);
}

static esp_err_t relay_cmd_handler(app_t *app, httpd_req_t *req, app_cmd_t cmd) {
  if (app_relay_busy(app)) return respond_error_json(req, 409, "relay busy");
  if (!app_enqueue(app, cmd)) return respond_error_json(req, 500, "queue full");
  cJSON *okj = cJSON_CreateObject();
  cJSON_AddBoolToObject(okj, "ok", true);
  return respond_json(req, 200, okj);
}

esp_err_t app_handle_relay_on(app_t *app, httpd_req_t *req, const char *body, size_t len) {
  (void)body; (void)len;
  return relay_cmd_handler(app, req, CMD_RELAY_ON);
}
esp_err_t app_handle_relay_off(app_t *app, httpd_req_t *req, const char *body, size_t len) {
  (void)body; (void)len;
  return relay_cmd_handler(app, req, CMD_RELAY_OFF);
}
esp_err_t app_handle_relay_toggle(app_t *app, httpd_req_t *req, const char *body, size_t len) {
  (void)body; (void)len;
  return relay_cmd_handler(app, req, CMD_RELAY_TOGGLE);
}
esp_err_t app_handle_relay_reboot(app_t *app, httpd_req_t *req, const char *body, size_t len) {
  (void)body; (void)len;
  return relay_cmd_handler(app, req, CMD_RELAY_REBOOT);
}

esp_err_t app_handle_get_watchdog(app_t *app, httpd_req_t *req, const char *body,
                                  size_t body_len) {
  (void)body;
  (void)body_len;
  watchdog_config_t snapshot;
  uint32_t now;
  const char *state;
  uint32_t failures;
  uint32_t reboots;
  if (app->lock != NULL) xSemaphoreTake(app->lock, portMAX_DELAY);
  now = now_ms();
  snapshot = app->config.watchdog;
  // Read the engine under the same lock the control task writes it with; the
  // values only feed a display, but a torn read is still avoidable cheaply.
  state = wd_state_to_str(wd_state(&app->engine));
  failures = wd_failures(&app->engine);
  reboots = wd_reboots_in_window(&app->engine, now);
  if (app->lock != NULL) xSemaphoreGive(app->lock);
  cJSON *root = watchdog_to_json(&snapshot);
  cJSON_AddStringToObject(root, "state", state);
  cJSON_AddNumberToObject(root, "failures", failures);
  cJSON_AddNumberToObject(root, "reboots", reboots);
  return respond_json(req, 200, root);
}

esp_err_t app_handle_post_watchdog(app_t *app, httpd_req_t *req, const char *body,
                                   size_t body_len) {
  cJSON *doc = cJSON_ParseWithLength(body, body_len);
  if (doc == NULL) return respond_error_json(req, 400, "invalid JSON");

  if (!cJSON_IsObject(doc)) {
    cJSON_Delete(doc);
    return respond_error_json(req, 400, "invalid JSON object");
  }
  char err[96] = {0};
  app_config_t candidate;
  if (app->lock != NULL) xSemaphoreTake(app->lock, portMAX_DELAY);
  candidate = app->config;
  bool ok = watchdog_from_json(doc, &candidate.watchdog, err, sizeof(err));
  cJSON_Delete(doc);
  if (ok) ok = config_validate(&candidate, err, sizeof(err));
  if (!ok) {
    if (app->lock != NULL) xSemaphoreGive(app->lock);
    return respond_error_json(req, 400, err[0] ? err : "invalid watchdog config");
  }
  if (!config_store_save(&candidate)) {
    if (app->lock != NULL) xSemaphoreGive(app->lock);
    return respond_error_json(req, 500, "config persistence failed");
  }
  app->config = candidate;
  build_runtime_config(app);
  wd_set_config(&app->engine, &app->config.watchdog);
  probe_runner_set_config(&app->probes, &app->config.watchdog);
  relay_machine_set_timings(&app->relay, app->config.watchdog.power_off_ms, RELAY_SETTLE_MS);
  if (app->lock != NULL) xSemaphoreGive(app->lock);

  log_event(app, EVT_CONFIG_CHANGED, "watchdog config saved");
  LOG_I("cfg", "watchdog config applied");
  cJSON *okj = cJSON_CreateObject();
  cJSON_AddBoolToObject(okj, "ok", true);
  return respond_json(req, 200, okj);
}

esp_err_t app_handle_watchdog_reset(app_t *app, httpd_req_t *req, const char *body,
                                    size_t body_len) {
  (void)body;
  (void)body_len;
  uint32_t now = now_ms();
  if (app->lock != NULL) xSemaphoreTake(app->lock, portMAX_DELAY);
  wd_reset_counters(&app->engine, now);
  wd_clear_lockout(&app->engine, now);
  if (app->lock != NULL) xSemaphoreGive(app->lock);
  log_event(app, EVT_CONFIG_CHANGED, "watchdog counters reset");
  cJSON *okj = cJSON_CreateObject();
  cJSON_AddBoolToObject(okj, "ok", true);
  return respond_json(req, 200, okj);
}

esp_err_t app_handle_events(app_t *app, httpd_req_t *req, const char *body,
                            size_t body_len) {
  (void)body;
  (void)body_len;
  cJSON *arr = cJSON_CreateArray();
  if (g_event_lock != NULL) xSemaphoreTake(g_event_lock, portMAX_DELAY);
  uint8_t n = event_log_size(&app->events);
  for (uint8_t i = 0; i < n; i++) {
    const log_event_t *e = event_log_newest(&app->events, i);
    if (e == NULL) break;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", event_type_to_str(e->type));
    cJSON_AddStringToObject(o, "label", event_type_to_str(e->type));
    cJSON_AddNumberToObject(o, "uptime", e->uptime_ms / 1000);
    cJSON_AddNumberToObject(o, "wall", e->wall_time);
    cJSON_AddStringToObject(o, "msg", e->message);
    cJSON_AddItemToArray(arr, o);
  }
  if (g_event_lock != NULL) xSemaphoreGive(g_event_lock);
  return respond_json(req, 200, arr);
}

esp_err_t app_handle_events_clear(app_t *app, httpd_req_t *req, const char *body,
                                  size_t body_len) {
  (void)body;
  (void)body_len;
  // The control task logs events concurrently; clear under the same lock used
  // by log_event and app_handle_events.
  if (g_event_lock != NULL) xSemaphoreTake(g_event_lock, portMAX_DELAY);
  event_log_clear(&app->events);
  if (g_event_lock != NULL) xSemaphoreGive(g_event_lock);
  event_store_mark_dirty();
  cJSON *okj = cJSON_CreateObject();
  cJSON_AddBoolToObject(okj, "ok", true);
  return respond_json(req, 200, okj);
}

esp_err_t app_handle_reboot_device(app_t *app, httpd_req_t *req, const char *body,
                                   size_t body_len) {
  (void)body;
  (void)body_len;
  LOG_W("reset", "device reboot requested via API");
  app_stage_reset(app, RESET_SOFTWARE);
  cJSON *okj = cJSON_CreateObject();
  cJSON_AddBoolToObject(okj, "ok", true);
  esp_err_t r = respond_json(req, 200, okj);
  vTaskDelay(pdMS_TO_TICKS(100));
  esp_restart();
  return r;
}

esp_err_t app_handle_factory_reset(app_t *app, httpd_req_t *req, const char *body,
                                   size_t body_len) {
  (void)body;
  (void)body_len;
  cJSON *okj = cJSON_CreateObject();
  cJSON_AddBoolToObject(okj, "ok", true);
  esp_err_t r = respond_json(req, 200, okj);
  vTaskDelay(pdMS_TO_TICKS(100));
  // factory_reset() mutates the shared app state (config, relay, engine); the
  // control task holds app->lock while it runs, so take it here as well. The
  // 100 ms delay above let the response reach the client first; during the
  // restart that follows, contenders on the lock simply block until the chip
  // resets.
  if (app->lock != NULL) xSemaphoreTake(app->lock, portMAX_DELAY);
  factory_reset(app);
  return r;
}
