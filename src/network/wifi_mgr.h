// wifi_mgr.h -- SoftAP + STA WiFi with backoff-based reconnect (C).
// The SoftAP is always available, independently of the STA state (out-of-band
// recovery channel). The STA only matters for the network watchdog.
//
// Thread safety: the WiFi/IP event handlers run on the esp_event task while
// the control task polls and the HTTP handlers reconfigure, so every access to
// the state fields below goes through `lock`.
#ifndef WIFI_MGR_H
#define WIFI_MGR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "config_model.h"

typedef struct {
  SemaphoreHandle_t lock;  // guards every field below (may be NULL on OOM)
  bool sta_configured;
  bool sta_connected;
  bool ap_active;
  int8_t rssi;
  char sta_ip[16];
  char ap_ssid[33];
  char ap_pass[64];
  uint8_t ap_channel;
  uint8_t ap_max_clients;
  char sta_ssid[33];
  char sta_pass[64];
  uint32_t backoff_ms;
  uint32_t next_retry_ms;
  uint32_t next_check_ms;  // STA status poll throttled to once per second
  bool radio_initialized;
  bool wifi_started;
  bool config_applied;
} wifi_mgr_t;

void wifi_mgr_init(wifi_mgr_t *w);
void wifi_mgr_apply_config(wifi_mgr_t *w, const app_config_t *cfg);
void wifi_mgr_tick(wifi_mgr_t *w);  // 1 Hz STA status check + backoff-driven retries

bool wifi_mgr_sta_connected(wifi_mgr_t *w);
bool wifi_mgr_ap_active(wifi_mgr_t *w);
int8_t wifi_mgr_rssi(wifi_mgr_t *w);
// Copy the STA IPv4 address into `out` (NUL-terminated, empty when no IP).
// Copy-out so callers never hold a pointer into shared state.
void wifi_mgr_sta_ip(wifi_mgr_t *w, char *out, size_t cap);

#endif /* WIFI_MGR_H */