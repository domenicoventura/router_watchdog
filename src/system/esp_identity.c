#include "esp_identity.h"

#include <esp_mac.h>
#include <esp_system.h>
#include <stdbool.h>
#include <stdio.h>

#include "config.h"

static uint8_t mac[6];
static bool mac_loaded = false;

static void load_mac(void) {
  if (!mac_loaded) {
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    mac_loaded = true;
  }
}

void esp_mac_str(char *out, size_t n) {
  load_mac();
  snprintf(out, n, "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4],
           mac[5]);
}

uint32_t mac_suffix(void) {
  load_mac();
  return ((uint32_t)mac[3] << 16) | ((uint32_t)mac[4] << 8) | mac[5];
}

void derive_default_ap_password(char *out, size_t n) {
  load_mac();
  // Documented derivation: "NR" + last 4 MAC bytes in hex. Not a secret in code.
  snprintf(out, n, "NR%02x%02x%02x%02x", mac[2], mac[3], mac[4], mac[5]);
}

void derive_default_ap_ssid(char *out, size_t n) {
  snprintf(out, n, AP_BASE_SSID "%04x", (unsigned)(mac_suffix() & 0xffff));
}

const char *reset_reason_str(void) {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power_on";
    case ESP_RST_EXT: return "external";  // matches reset_kind_to_str()
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "other_wdt";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "sdio";
    case ESP_RST_USB: return "usb";
    default: return "unknown";
  }
}
