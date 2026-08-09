#include "config_store.h"

#include <nvs_flash.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config_json.h"
#include "system/logger.h"
#include "system/mono_time.h"

#define NVS_NAMESPACE "rw"
#define KEY_CONFIG_LEGACY "app_cfg"
#define KEY_CONFIG_A "cfg_a"
#define KEY_CONFIG_B "cfg_b"
#define KEY_RELAY "relay_last"
#define KEY_TLS_CERT_A "tls_cert_a"
#define KEY_TLS_CERT_B "tls_cert_b"
#define KEY_TLS_KEY_A "tls_key_a"
#define KEY_TLS_KEY_B "tls_key_b"
#define KEY_TLS_SLOT "tls_slot"
#define KEY_REBOOT "last_reboot"
#define KEY_RESET "last_reset"
#define KEY_RESET_STAGE "reset_stage"
#define MAX_CONFIG_JSON 8192u
#define MAX_TLS_PEM 8192u
#define CONFIG_MAGIC 0x52574346u
#define REBOOT_MAGIC 0x52575242u
#define RESET_MAGIC 0x52535401u
#define TLS_SLOT_NONE 0xffu

struct config_record_header {
  uint32_t magic;
  uint32_t generation;
  uint32_t json_len;
  uint32_t checksum;
};

typedef struct {
  uint32_t magic;
  config_reboot_record_t record;
  uint32_t checksum;
} reboot_record_t;

typedef struct {
  uint32_t magic;
  config_reset_record_t record;
  uint32_t checksum;
} reset_record_t;

static nvs_handle_t nvs;
static config_store_t store;

static uint32_t checksum32(const void *data, size_t len) {
  const uint8_t *p = (const uint8_t *)data;
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; i++) {
    h ^= p[i];
    h *= 16777619u;
  }
  return h;
}

static void set_relay_last_value(bool on) {
  if (store.has_relay_last && store.relay_last == on) return;
  store.relay_last = on;
  store.has_relay_last = true;
  store.dirty_relay = true;
}

static bool read_relay_last(void) {
  uint8_t value = 1;
  if (nvs_get_u8(nvs, KEY_RELAY, &value) == ESP_OK) {
    store.relay_last = value != 0;
    store.has_relay_last = true;
  }
  return store.has_relay_last;
}

void config_store_init(void) {
  memset(&store, 0, sizeof(store));
  store.relay_last = true;
  store.active_slot = -1;
  nvs = 0;

  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    err = nvs_flash_erase();
    if (err == ESP_OK) err = nvs_flash_init();
  }
  if (err != ESP_OK) {
    LOG_E("nvs", "nvs_flash_init failed (%s)", esp_err_to_name(err));
    return;
  }
  err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
  if (err != ESP_OK) {
    LOG_E("nvs", "nvs_open failed (%s)", esp_err_to_name(err));
    return;
  }
  store.nvs_ready = true;
  read_relay_last();
}

static bool load_record(const char *key, app_config_t *out, uint32_t *generation,
                        uint32_t *checksum) {
  size_t size = 0;
  esp_err_t err = nvs_get_blob(nvs, key, NULL, &size);
  if (err == ESP_ERR_NVS_NOT_FOUND) return false;
  if (err != ESP_OK || size < sizeof(struct config_record_header) ||
      size > sizeof(struct config_record_header) + MAX_CONFIG_JSON) {
    return false;
  }

  uint8_t *blob = malloc(size);
  if (blob == NULL) return false;
  size_t actual = size;
  err = nvs_get_blob(nvs, key, blob, &actual);
  if (err != ESP_OK || actual != size) {
    free(blob);
    return false;
  }

  struct config_record_header header;
  memcpy(&header, blob, sizeof(header));
  bool valid = header.magic == CONFIG_MAGIC &&
               header.json_len == size - sizeof(header) && header.json_len > 0 &&
               checksum32(blob + sizeof(header), header.json_len) == header.checksum;
  if (valid) {
    char *json = malloc((size_t)header.json_len + 1);
    if (json == NULL) {
      free(blob);
      return false;
    }
    memcpy(json, blob + sizeof(header), header.json_len);
    json[header.json_len] = '\0';
    cJSON *root = cJSON_ParseWithLength(json, header.json_len);
    free(json);
    if (root == NULL) {
      valid = false;
    } else {
      char error[96] = {0};
      config_defaults(out);
      valid = config_from_json(root, out, error, sizeof(error)) &&
              config_validate(out, error, sizeof(error));
      cJSON_Delete(root);
    }
  }
  if (valid) {
    *generation = header.generation;
    *checksum = header.checksum;
  }
  free(blob);
  return valid;
}

static bool load_legacy(app_config_t *out) {
  size_t len = 0;
  esp_err_t err = nvs_get_str(nvs, KEY_CONFIG_LEGACY, NULL, &len);
  if (err != ESP_OK || len == 0 || len > MAX_CONFIG_JSON) return false;
  char *buf = malloc(len);
  if (buf == NULL) return false;
  size_t actual = len;
  err = nvs_get_str(nvs, KEY_CONFIG_LEGACY, buf, &actual);
  if (err != ESP_OK || actual != len) {
    free(buf);
    return false;
  }
  cJSON *root = cJSON_ParseWithLength(buf, len - 1);
  free(buf);
  if (root == NULL) return false;
  char error[96] = {0};
  config_defaults(out);
  bool ok = config_from_json(root, out, error, sizeof(error)) &&
            config_validate(out, error, sizeof(error));
  cJSON_Delete(root);
  return ok;
}

bool config_store_load(app_config_t *out, bool *was_corrupt) {
  if (out == NULL) return false;
  config_defaults(out);
  if (was_corrupt != NULL) *was_corrupt = false;
  if (!store.nvs_ready) {
    if (was_corrupt != NULL) *was_corrupt = true;
    return false;
  }
  read_relay_last();

  app_config_t *a = malloc(sizeof(*a));
  app_config_t *b = malloc(sizeof(*b));
  if (a == NULL || b == NULL) {
    free(a);
    free(b);
    if (was_corrupt != NULL) *was_corrupt = true;
    return false;
  }
  uint32_t gen_a = 0, gen_b = 0, crc_a = 0, crc_b = 0;
  bool valid_a = load_record(KEY_CONFIG_A, a, &gen_a, &crc_a);
  bool valid_b = load_record(KEY_CONFIG_B, b, &gen_b, &crc_b);
  if (valid_a || valid_b) {
    if (valid_a && (!valid_b || gen_a >= gen_b)) {
      *out = *a;
      store.active_slot = 0;
      store.generation = gen_a;
      store.active_crc = crc_a;
    } else {
      *out = *b;
      store.active_slot = 1;
      store.generation = gen_b;
      store.active_crc = crc_b;
    }
    free(a);
    free(b);
    return true;
  }
  free(a);
  free(b);

  if (load_legacy(out)) {
    LOG_W("cfg", "migrating legacy configuration record");
    if (!config_store_save(out) && was_corrupt != NULL) *was_corrupt = true;
    return true;
  }

  size_t legacy_len = 0;
  esp_err_t legacy_err = nvs_get_str(nvs, KEY_CONFIG_LEGACY, NULL, &legacy_len);
  if (legacy_err != ESP_ERR_NVS_NOT_FOUND && was_corrupt != NULL) *was_corrupt = true;
  return false;
}

bool config_store_save(const app_config_t *cfg) {
  if (!store.nvs_ready || cfg == NULL) return false;
  char error[96] = {0};
  if (!config_validate(cfg, error, sizeof(error))) {
    LOG_E("cfg", "refusing invalid config: %s", error);
    return false;
  }

  cJSON *root = config_to_json(cfg);
  if (root == NULL) return false;
  char *json = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (json == NULL) return false;
  size_t json_len = strlen(json);
  uint32_t crc = checksum32(json, json_len);
  if (store.active_slot >= 0 && store.active_crc == crc) {
    cJSON_free(json);
    return true;
  }
  if (json_len > MAX_CONFIG_JSON) {
    cJSON_free(json);
    return false;
  }

  struct config_record_header header = {
      .magic = CONFIG_MAGIC,
      .generation = store.generation + 1,
      .json_len = (uint32_t)json_len,
      .checksum = crc,
  };
  size_t total = sizeof(header) + json_len;
  uint8_t *blob = malloc(total);
  if (blob == NULL) {
    cJSON_free(json);
    return false;
  }
  memcpy(blob, &header, sizeof(header));
  memcpy(blob + sizeof(header), json, json_len);
  cJSON_free(json);

  int slot = store.active_slot == 0 ? 1 : 0;
  const char *key = slot == 0 ? KEY_CONFIG_A : KEY_CONFIG_B;
  esp_err_t err = nvs_set_blob(nvs, key, blob, total);
  if (err == ESP_OK) err = nvs_commit(nvs);
  free(blob);
  if (err != ESP_OK) {
    LOG_E("cfg", "config save failed (%s)", esp_err_to_name(err));
    return false;
  }
  store.active_slot = (int8_t)slot;
  store.generation = header.generation;
  store.active_crc = crc;
  return true;
}

void config_store_set_relay_last(bool on) { set_relay_last_value(on); }

bool config_store_relay_last(bool *ok) {
  if (ok != NULL) *ok = store.has_relay_last;
  return store.relay_last;
}

void config_store_mark_dirty(void) { store.dirty_relay = true; }

void config_store_tick(void) {
  if (!store.nvs_ready || !store.dirty_relay) return;
  uint32_t now = now_ms();
  if (store.retry_after_ms != 0 && now < store.retry_after_ms) return;
  if (store.last_write_ms != 0 && now - store.last_write_ms < 2000) return;

  uint8_t value = store.relay_last ? 1 : 0;
  esp_err_t err = nvs_set_u8(nvs, KEY_RELAY, value);
  if (err == ESP_OK) err = nvs_commit(nvs);
  if (err != ESP_OK) {
    LOG_E("nvs", "relay state save failed (%s)", esp_err_to_name(err));
    store.retry_after_ms = now + 2000;
    return;
  }
  store.last_write_ms = now;
  store.retry_after_ms = 0;
  store.dirty_relay = false;
}

bool config_store_factory_reset(void) {
  if (!store.nvs_ready) return false;
  esp_err_t err = nvs_erase_all(nvs);
  if (err == ESP_OK) err = nvs_commit(nvs);
  if (err != ESP_OK) {
    LOG_E("nvs", "factory reset failed (%s)", esp_err_to_name(err));
    return false;
  }
  store.dirty_relay = false;
  store.has_relay_last = false;
  store.relay_last = true;
  store.active_slot = -1;
  store.generation = 0;
  store.active_crc = 0;
  return true;
}

static bool load_blob(const char *key, char **out, size_t *out_len, size_t max_size) {
  *out = NULL;
  *out_len = 0;
  size_t size = 0;
  esp_err_t err = nvs_get_blob(nvs, key, NULL, &size);
  if (err != ESP_OK || size == 0 || size > max_size) return false;
  char *value = malloc(size + 1);
  if (value == NULL) return false;
  size_t actual = size;
  err = nvs_get_blob(nvs, key, value, &actual);
  if (err != ESP_OK || actual != size) {
    free(value);
    return false;
  }
  value[size] = '\0';
  *out = value;
  *out_len = size;
  return true;
}

bool config_store_tls_load(char **cert_pem, size_t *cert_len,
                           char **key_pem, size_t *key_len) {
  if (!store.nvs_ready || cert_pem == NULL || cert_len == NULL ||
      key_pem == NULL || key_len == NULL) return false;
  *cert_pem = NULL;
  *key_pem = NULL;
  *cert_len = 0;
  *key_len = 0;
  uint8_t slot = TLS_SLOT_NONE;
  esp_err_t err = nvs_get_u8(nvs, KEY_TLS_SLOT, &slot);
  if (err != ESP_OK || slot > 1) return false;
  const char *cert_key = slot == 0 ? KEY_TLS_CERT_A : KEY_TLS_CERT_B;
  const char *private_key = slot == 0 ? KEY_TLS_KEY_A : KEY_TLS_KEY_B;
  if (!load_blob(cert_key, cert_pem, cert_len, MAX_TLS_PEM) ||
      !load_blob(private_key, key_pem, key_len, MAX_TLS_PEM)) {
    free(*cert_pem);
    free(*key_pem);
    *cert_pem = NULL;
    *key_pem = NULL;
    *cert_len = 0;
    *key_len = 0;
    return false;
  }
  return true;
}

bool config_store_tls_save(const char *cert_pem, size_t cert_len,
                           const char *key_pem, size_t key_len) {
  if (!store.nvs_ready || cert_pem == NULL || key_pem == NULL || cert_len == 0 ||
      key_len == 0 || cert_len > MAX_TLS_PEM || key_len > MAX_TLS_PEM) return false;
  uint8_t active = TLS_SLOT_NONE;
  nvs_get_u8(nvs, KEY_TLS_SLOT, &active);
  uint8_t slot = active == 0 ? 1 : 0;
  const char *cert_key = slot == 0 ? KEY_TLS_CERT_A : KEY_TLS_CERT_B;
  const char *private_key = slot == 0 ? KEY_TLS_KEY_A : KEY_TLS_KEY_B;
  esp_err_t err = nvs_set_blob(nvs, cert_key, cert_pem, cert_len);
  if (err == ESP_OK) err = nvs_set_blob(nvs, private_key, key_pem, key_len);
  if (err == ESP_OK) err = nvs_commit(nvs);
  if (err == ESP_OK) err = nvs_set_u8(nvs, KEY_TLS_SLOT, slot);
  if (err == ESP_OK) err = nvs_commit(nvs);
  if (err != ESP_OK) {
    LOG_E("tls", "TLS credential save failed (%s)", esp_err_to_name(err));
    return false;
  }
  return true;
}

bool config_store_tls_clear(void) {
  if (!store.nvs_ready) return false;
  esp_err_t err = nvs_erase_key(nvs, KEY_TLS_CERT_A);
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = nvs_erase_key(nvs, KEY_TLS_CERT_B);
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = nvs_erase_key(nvs, KEY_TLS_KEY_A);
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = nvs_erase_key(nvs, KEY_TLS_KEY_B);
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = nvs_erase_key(nvs, KEY_TLS_SLOT);
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = nvs_commit(nvs);
  return err == ESP_OK;
}

bool config_store_reboot_load(config_reboot_record_t *out) {
  if (!store.nvs_ready || out == NULL) return false;
  reboot_record_t record;
  size_t size = sizeof(record);
  if (nvs_get_blob(nvs, KEY_REBOOT, &record, &size) != ESP_OK || size != sizeof(record) ||
      record.magic != REBOOT_MAGIC || checksum32(&record.record, sizeof(record.record)) != record.checksum)
    return false;
  *out = record.record;
  return true;
}

bool config_store_reboot_save(const config_reboot_record_t *record) {
  if (!store.nvs_ready || record == NULL) return false;
  reboot_record_t stored = {
      .magic = REBOOT_MAGIC,
      .record = *record,
      .checksum = checksum32(record, sizeof(*record)),
  };
  esp_err_t err = nvs_set_blob(nvs, KEY_REBOOT, &stored, sizeof(stored));
  if (err == ESP_OK) err = nvs_commit(nvs);
  return err == ESP_OK;
}

bool config_store_reboot_clear(void) {
  if (!store.nvs_ready) return false;
  esp_err_t err = nvs_erase_key(nvs, KEY_REBOOT);
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = nvs_commit(nvs);
  return err == ESP_OK;
}

const char *reset_kind_to_str(uint8_t kind) {
  switch (kind) {
    case RESET_UNKNOWN: return "unknown";
    case RESET_POWER_ON: return "power_on";
    case RESET_EXT: return "external";
    case RESET_SOFTWARE: return "software";
    case RESET_PANIC: return "panic";
    case RESET_INT_WDT: return "interrupt_wdt";
    case RESET_TASK_WDT: return "task_wdt";
    case RESET_OTHER_WDT: return "other_wdt";
    case RESET_DEEPSLEEP: return "deep_sleep";
    case RESET_BROWNOUT: return "brownout";
    case RESET_SDIO: return "sdio";
    case RESET_USB: return "usb";
    case RESET_OTA: return "ota";
    case RESET_FACTORY: return "factory";
    default: return "unknown";
  }
}

static bool reset_read_key(const char *key, config_reset_record_t *out) {
  if (out == NULL) return false;
  reset_record_t stored;
  size_t size = sizeof(stored);
  if (nvs_get_blob(nvs, key, &stored, &size) != ESP_OK || size != sizeof(stored) ||
      stored.magic != RESET_MAGIC ||
      checksum32(&stored.record, sizeof(stored.record)) != stored.checksum) {
    return false;
  }
  *out = stored.record;
  return true;
}

static esp_err_t reset_write_key(const char *key, const config_reset_record_t *record) {
  if (record == NULL) return ESP_ERR_INVALID_ARG;
  reset_record_t stored = {
      .magic = RESET_MAGIC,
      .record = *record,
      .checksum = checksum32(record, sizeof(*record)),
  };
  esp_err_t err = nvs_set_blob(nvs, key, &stored, sizeof(stored));
  if (err == ESP_OK) err = nvs_commit(nvs);
  return err;
}

bool config_store_reset_load(config_reset_record_t *out) {
  if (!store.nvs_ready) return false;
  return reset_read_key(KEY_RESET, out);
}

bool config_store_reset_stage(const config_reset_record_t *record) {
  if (!store.nvs_ready) return false;
  return reset_write_key(KEY_RESET_STAGE, record) == ESP_OK;
}

bool config_store_reset_consume(config_reset_record_t *out) {
  if (!store.nvs_ready) return false;
  if (!reset_read_key(KEY_RESET_STAGE, out)) return false;
  esp_err_t err = nvs_erase_key(nvs, KEY_RESET_STAGE);
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = nvs_commit(nvs);
  return err == ESP_OK;
}

bool config_store_reset_save(const config_reset_record_t *record) {
  if (!store.nvs_ready) return false;
  return reset_write_key(KEY_RESET, record) == ESP_OK;
}
