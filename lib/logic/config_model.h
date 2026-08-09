// config_model.h -- configuration data model, defaults and validation (C).
// Pure C with no hardware dependencies so it can be unit-tested on the host.
#ifndef CONFIG_MODEL_H
#define CONFIG_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CONFIG_VERSION 1u
#define MAX_PROBES 8u

typedef enum {
  BOOT_POLICY_RESTORE_LAST = 0,  // restore the last persisted relay state
  BOOT_POLICY_ALWAYS_ON = 1,     // target powered after every boot
  BOOT_POLICY_ALWAYS_OFF = 2
} boot_policy_t;

typedef enum {
  PROBE_PING = 0,     // ICMP echo
  PROBE_TCP = 1,      // TCP connect to host:port
  PROBE_HTTP = 2,     // HTTP GET of host:port + url
  PROBE_DNS = 3       // DNS resolution of a hostname
} probe_type_t;

const char *boot_policy_to_str(boot_policy_t p);
bool boot_policy_from_str(const char *s, boot_policy_t *out);
const char *probe_type_to_str(probe_type_t p);
bool probe_type_from_str(const char *s, probe_type_t *out);

typedef struct {
  probe_type_t type;
  char target[64];
  uint16_t port;   // tcp / http
  char url[160];   // http path
} probe_config_t;

typedef struct {
  bool enabled;
  bool mode_all;            // true: ALL probes must fail to trigger; false: ANY
  uint32_t interval_ms;     // probe interval
  uint32_t timeout_ms;      // per-probe timeout
  uint16_t failure_threshold;  // consecutive failures before SUSPECT
  uint16_t success_threshold;  // consecutive successes to declare recovery
  uint16_t confirm_failures;   // extra failures (after threshold) before acting
  uint32_t boot_grace_ms;      // wait after power-on before monitoring
  uint32_t power_off_ms;       // relay OFF duration during a power cycle
  uint16_t max_reboots;        // max power cycles per window
  uint32_t window_ms;          // rate-limit window
  probe_config_t probes[MAX_PROBES];
  uint8_t probe_count;
} watchdog_config_t;

// MQTT client settings. Events are published to `<topic>/event` while the STA
// link is up; offline events are dropped (best-effort telemetry). TLS requires
// `tls` true + port 8883, else plain TCP 1883.
typedef struct {
  bool enabled;
  char host[128];
  uint16_t port;
  char username[64];
  char password[64];
  char topic[96];  // base topic; events published to "<topic>/event"
  bool tls;
} mqtt_config_t;

typedef struct {
  char device_name[40];
  boot_policy_t boot_policy;

  // SoftAP
  char ap_ssid[33];
  char ap_password[64];
  uint8_t ap_channel;
  uint8_t ap_max_clients;

  // STA
  char wifi_ssid[33];
  char wifi_password[64];
  bool wifi_enabled;

  // HTTPS Basic auth
  char http_user[32];
  char http_password[64];  // empty -> derived at runtime, never returned by the API

  mqtt_config_t mqtt;
  watchdog_config_t watchdog;
  uint32_t config_version;
} app_config_t;

// Safe, known-good defaults. The watchdog is DISABLED until configured.
void config_defaults(app_config_t *c);

// Returns true when the config is safe to use; on failure `err` (if given)
// receives a human-readable reason.
bool config_validate(const app_config_t *c, char *err, size_t err_len);

#endif /* CONFIG_MODEL_H */
