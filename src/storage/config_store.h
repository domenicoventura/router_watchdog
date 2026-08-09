// config_store.h -- NVS persistence for configuration, TLS credentials and state.
#ifndef CONFIG_STORE_H
#define CONFIG_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config_model.h"

typedef struct {
  bool dirty_relay;
  bool relay_last;
  bool has_relay_last;
  uint32_t last_write_ms;
  bool nvs_ready;
  int8_t active_slot;
  uint32_t generation;
  uint32_t active_crc;
  uint32_t retry_after_ms;
} config_store_t;

typedef struct {
  uint8_t kind;
  uint32_t uptime_ms;
  uint32_t wall_time;
  uint32_t boot_id;
} config_reboot_record_t;

typedef enum {
  RESET_UNKNOWN = 0,
  RESET_POWER_ON,
  RESET_EXT,
  RESET_SOFTWARE,
  RESET_PANIC,
  RESET_INT_WDT,
  RESET_TASK_WDT,
  RESET_OTHER_WDT,
  RESET_DEEPSLEEP,
  RESET_BROWNOUT,
  RESET_SDIO,
  RESET_USB,
  RESET_OTA,
  RESET_FACTORY
} reset_kind_t;

// Last ESP32 reboot (the chip itself restarting), as distinct from the relay
// power-cycle record `config_reboot_record_t` which tracks the controlled
// device. For graceful resets (OTA, reboot API, factory reset) we stage this
// record before esp_restart() and consume it at the next boot; brownout/panic
// can only be detected at boot via esp_reset_reason().
typedef struct {
  uint8_t kind;       // reset_kind_t
  uint32_t uptime_ms; // uptime of the run that ended (0 when unknown, e.g. crash)
  uint32_t wall_time; // epoch seconds (NTP), 0 while unsynced
  uint32_t boot_id;   // boot id of the run that ended (0 when unknown)
} config_reset_record_t;

const char *reset_kind_to_str(uint8_t kind);

void config_store_init(void);

// Loads the newest valid configuration record. Missing data means first boot;
// malformed data sets was_corrupt and returns safe defaults.
bool config_store_load(app_config_t *out, bool *was_corrupt);
bool config_store_save(const app_config_t *cfg);

// Relay last state (used by the RESTORE_LAST boot policy).
void config_store_set_relay_last(bool on);
bool config_store_relay_last(bool *ok);
void config_store_mark_dirty(void);
void config_store_tick(void);
bool config_store_factory_reset(void);

// TLS credentials are NUL-terminated PEM strings allocated by load().
bool config_store_tls_load(char **cert_pem, size_t *cert_len,
                           char **key_pem, size_t *key_len);
bool config_store_tls_save(const char *cert_pem, size_t cert_len,
                           const char *key_pem, size_t key_len);
bool config_store_tls_clear(void);

bool config_store_reboot_load(config_reboot_record_t *out);
bool config_store_reboot_save(const config_reboot_record_t *record);
bool config_store_reboot_clear(void);

// Last ESP32 reset record. Graceful paths stage a record before restart; boot
// consumes any staged one (precise reason+time), else synthesizes one from
// esp_reset_reason().
bool config_store_reset_load(config_reset_record_t *out);
bool config_store_reset_stage(const config_reset_record_t *record);  // before esp_restart()
bool config_store_reset_consume(config_reset_record_t *out);         // at boot, clears staged
bool config_store_reset_save(const config_reset_record_t *record);   // persist the final record

#endif /* CONFIG_STORE_H */
