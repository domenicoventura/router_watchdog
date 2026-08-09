// config.h -- board configuration for the Network Recovery Plug (C).
// All pins are configurable here; nothing in the application hard-codes them.
#ifndef CONFIG_H
#define CONFIG_H

#include <stddef.h>
#include <stdint.h>

// ---------------------------------------------------------------------------
// GPIO
// ---------------------------------------------------------------------------
#define RELAY_GPIO        4   // relay driver (active high -> target powered)
#define BUTTON_GPIO       5   // user button, active low (internal pull-up)
#define LED_GPIO          6   // status LED, active high

#define RELAY_SETTLE_MS   150  // contact settle time after a GPIO change

// ---------------------------------------------------------------------------
// Serial / logging
// ---------------------------------------------------------------------------
#define SERIAL_BAUD       115200

// ---------------------------------------------------------------------------
// SoftAP defaults (suffix derived from the MAC at runtime)
// ---------------------------------------------------------------------------
#define AP_BASE_SSID         "NetworkRecovery-"
#define AP_DEFAULT_CHANNEL   1
#define AP_DEFAULT_MAX_CLIENTS 4

// ---------------------------------------------------------------------------
// HTTPS server
// ---------------------------------------------------------------------------
#define HTTPS_PORT       443
#define MAX_BODY_SIZE    (4 * 1024)          // JSON request bodies
#define MAX_OTA_SIZE     (8 * 1024 * 1024)   // upper bound for OTA uploads

// How long an OTA completion waits for the broker to acknowledge the final
// ota_end event before esp_restart() (QoS 1 PUBACK). Short so a stuck broker
// never delays the reboot for long; when offline the event is buffered and
// the wait returns immediately.
#define MQTT_OTA_PUBLISH_TIMEOUT_MS 3000u

// ---------------------------------------------------------------------------
// Firmware identity
// ---------------------------------------------------------------------------
// Overridable at build time (e.g. PLATFORMIO_BUILD_FLAGS="-DFW_VERSION=\"1.1.0\"")
// so OTA test builds can carry distinct version strings.
#ifndef FW_VERSION
#define FW_VERSION "1.0.0"
#endif

// ---------------------------------------------------------------------------
// Tasks
// ---------------------------------------------------------------------------
#define CONTROL_TASK_STACK 4096
// The probe task runs lwIP socket/select operations, a raw DNS resolver and
// esp_ping; those paths need more than 4 KB (observed stack overflow with the
// watchdog enabled once STA was connected). 8 KB is the safe size.
#define PROBE_TASK_STACK   8192
#define CONTROL_TASK_PRIO  3
#define PROBE_TASK_PRIO    2

#endif /* CONFIG_H */
