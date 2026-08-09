#include "wifi_mgr.h"

#include <esp_event.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <string.h>

#include "system/logger.h"
#include "system/mono_time.h"

static wifi_mgr_t *g_w = NULL;

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
  (void)arg;
  (void)base;
  if (g_w == NULL) return;
  switch (id) {
    case WIFI_EVENT_STA_START: {
      bool connect_now = false;
      if (g_w->lock != NULL) xSemaphoreTake(g_w->lock, portMAX_DELAY);
      connect_now = g_w->sta_configured;
      if (connect_now) g_w->next_retry_ms = now_ms() + 2000;
      if (g_w->lock != NULL) xSemaphoreGive(g_w->lock);
      if (connect_now) esp_wifi_connect();
      break;
    }
    case WIFI_EVENT_STA_CONNECTED:
      if (g_w->lock != NULL) xSemaphoreTake(g_w->lock, portMAX_DELAY);
      g_w->sta_connected = true;
      g_w->backoff_ms = 0;
      if (g_w->lock != NULL) xSemaphoreGive(g_w->lock);
      LOG_I("wifi", "STA connected");
      break;
    case WIFI_EVENT_STA_DISCONNECTED: {
      wifi_event_sta_disconnected_t *e = (wifi_event_sta_disconnected_t *)data;
      if (g_w->lock != NULL) xSemaphoreTake(g_w->lock, portMAX_DELAY);
      g_w->sta_connected = false;
      g_w->sta_ip[0] = '\0';
      if (g_w->lock != NULL) xSemaphoreGive(g_w->lock);
      LOG_W("wifi", "STA disconnected (reason %d)", e != NULL ? (int)e->reason : -1);
      break;
    }
    case WIFI_EVENT_AP_START:
      if (g_w->lock != NULL) xSemaphoreTake(g_w->lock, portMAX_DELAY);
      g_w->ap_active = true;
      if (g_w->lock != NULL) xSemaphoreGive(g_w->lock);
      LOG_I("wifi", "SoftAP started");
      break;
    case WIFI_EVENT_AP_STOP:
      if (g_w->lock != NULL) xSemaphoreTake(g_w->lock, portMAX_DELAY);
      g_w->ap_active = false;
      if (g_w->lock != NULL) xSemaphoreGive(g_w->lock);
      LOG_W("wifi", "SoftAP stopped");
      break;
    default:
      break;
  }
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
  (void)arg;
  (void)base;
  if (g_w == NULL) return;
  if (id == IP_EVENT_STA_GOT_IP) {
    ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
    if (e != NULL) {
      if (g_w->lock != NULL) xSemaphoreTake(g_w->lock, portMAX_DELAY);
      snprintf(g_w->sta_ip, sizeof(g_w->sta_ip), IPSTR, IP2STR(&e->ip_info.ip));
      if (g_w->lock != NULL) xSemaphoreGive(g_w->lock);
      LOG_I("wifi", "STA got IP %s", g_w->sta_ip);
    }
  } else if (id == IP_EVENT_STA_LOST_IP) {
    if (g_w->lock != NULL) xSemaphoreTake(g_w->lock, portMAX_DELAY);
    g_w->sta_ip[0] = '\0';
    if (g_w->lock != NULL) xSemaphoreGive(g_w->lock);
    LOG_W("wifi", "STA lost IP");
  }
}

static void fill_ap_config(const wifi_mgr_t *w, wifi_config_t *ap) {
  memset(ap, 0, sizeof(*ap));
  strncpy((char *)ap->ap.ssid, w->ap_ssid, sizeof(ap->ap.ssid) - 1);
  ap->ap.ssid_len = (uint8_t)strlen(w->ap_ssid);
  ap->ap.channel = w->ap_channel;
  ap->ap.max_connection = w->ap_max_clients;
  if (w->ap_pass[0] != '\0') {
    ap->ap.authmode = WIFI_AUTH_WPA2_PSK;
    strncpy((char *)ap->ap.password, w->ap_pass, sizeof(ap->ap.password) - 1);
  } else {
    ap->ap.authmode = WIFI_AUTH_OPEN;
  }
}

static void fill_sta_config(const wifi_mgr_t *w, wifi_config_t *sta) {
  memset(sta, 0, sizeof(*sta));
  strncpy((char *)sta->sta.ssid, w->sta_ssid, sizeof(sta->sta.ssid) - 1);
  strncpy((char *)sta->sta.password, w->sta_pass, sizeof(sta->sta.password) - 1);
}

void wifi_mgr_init(wifi_mgr_t *w) {
  memset(w, 0, sizeof(*w));
  w->lock = xSemaphoreCreateMutex();
  g_w = w;

  if (esp_netif_init() != ESP_OK) {
    LOG_E("wifi", "esp_netif_init failed");
    return;
  }
  if (esp_event_loop_create_default() != ESP_OK) {
    // Already created (or no event loop): WiFi events would never be delivered.
    LOG_E("wifi", "event loop unavailable");
    return;
  }
  esp_netif_create_default_wifi_ap();
  esp_netif_create_default_wifi_sta();

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  if (esp_wifi_init(&cfg) != ESP_OK) {
    LOG_E("wifi", "esp_wifi_init failed");
    return;
  }
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (w->lock != NULL) xSemaphoreTake(w->lock, portMAX_DELAY);
  w->radio_initialized = true;
  if (w->lock != NULL) xSemaphoreGive(w->lock);

  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL);
  esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_ip_event, NULL);
}

void wifi_mgr_apply_config(wifi_mgr_t *w, const app_config_t *cfg) {
  if (w == NULL || cfg == NULL) return;

  // Serialize against the event task (which updates state) and the control
  // task (which polls it). esp_wifi_* calls never take our lock, so there is
  // no lock-order inversion with the event handlers.
  if (w->lock != NULL) xSemaphoreTake(w->lock, portMAX_DELAY);
  if (!w->radio_initialized) {
    if (w->lock != NULL) xSemaphoreGive(w->lock);
    return;
  }

  bool first = !w->config_applied;
  bool ap_change = first || strcmp(w->ap_ssid, cfg->ap_ssid) != 0 ||
                   strcmp(w->ap_pass, cfg->ap_password) != 0 ||
                   w->ap_channel != cfg->ap_channel ||
                   w->ap_max_clients != cfg->ap_max_clients;
  bool sta_change = first || w->sta_configured != cfg->wifi_enabled ||
                    strcmp(w->sta_ssid, cfg->wifi_ssid) != 0 ||
                    strcmp(w->sta_pass, cfg->wifi_password) != 0;

  strncpy(w->ap_ssid, cfg->ap_ssid, sizeof(w->ap_ssid) - 1);
  w->ap_ssid[sizeof(w->ap_ssid) - 1] = '\0';
  strncpy(w->ap_pass, cfg->ap_password, sizeof(w->ap_pass) - 1);
  w->ap_pass[sizeof(w->ap_pass) - 1] = '\0';
  w->ap_channel = cfg->ap_channel;
  w->ap_max_clients = cfg->ap_max_clients;
  w->sta_configured = cfg->wifi_enabled;
  strncpy(w->sta_ssid, cfg->wifi_ssid, sizeof(w->sta_ssid) - 1);
  w->sta_ssid[sizeof(w->sta_ssid) - 1] = '\0';
  strncpy(w->sta_pass, cfg->wifi_password, sizeof(w->sta_pass) - 1);
  w->sta_pass[sizeof(w->sta_pass) - 1] = '\0';

  if (ap_change || sta_change) {
    wifi_mode_t mode = w->sta_configured ? WIFI_MODE_APSTA : WIFI_MODE_AP;
    wifi_config_t ap;
    fill_ap_config(w, &ap);
    esp_err_t err = esp_wifi_set_mode(mode);
    if (err == ESP_OK && (first || ap_change)) err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    if (err != ESP_OK) {
      w->config_applied = false;
      if (w->lock != NULL) xSemaphoreGive(w->lock);
      LOG_E("wifi", "AP configuration failed (%s)", esp_err_to_name(err));
      return;
    }

    if (w->sta_configured) {
      wifi_config_t sta;
      fill_sta_config(w, &sta);
      err = esp_wifi_set_config(WIFI_IF_STA, &sta);
      if (err != ESP_OK) {
        w->config_applied = false;
        if (w->lock != NULL) xSemaphoreGive(w->lock);
        LOG_E("wifi", "STA configuration failed (%s)", esp_err_to_name(err));
        return;
      }
    } else if (w->wifi_started) {
      esp_wifi_disconnect();
      w->sta_connected = false;
      w->sta_ip[0] = '\0';
    }

    if (!w->wifi_started) {
      err = esp_wifi_start();
      if (err != ESP_OK) {
        LOG_E("wifi", "wifi start failed (%s)", esp_err_to_name(err));
        w->ap_active = false;
        if (w->lock != NULL) xSemaphoreGive(w->lock);
        return;
      }
      w->wifi_started = true;
      w->ap_active = true;
    } else if (sta_change && w->sta_configured) {
      esp_wifi_disconnect();
      esp_wifi_connect();
    }

    if (sta_change) {
      w->backoff_ms = 0;
      w->next_retry_ms = now_ms() + 2000;
      w->next_check_ms = 0;  // re-check immediately with the new config
    }
    w->config_applied = true;
    LOG_I("wifi", "SoftAP up: %s, IP 192.168.4.1, ch %u, %u clients max", w->ap_ssid,
          (unsigned)w->ap_channel, (unsigned)w->ap_max_clients);
  }
  if (w->lock != NULL) xSemaphoreGive(w->lock);
}

void wifi_mgr_tick(wifi_mgr_t *w) {
  if (w == NULL) return;

  uint32_t now = now_ms();
  bool wifi_started = false;
  bool sta_connected = false;
  bool sta_configured = false;
  uint32_t next_check = 0;
  if (w->lock != NULL) xSemaphoreTake(w->lock, portMAX_DELAY);
  wifi_started = w->wifi_started;
  sta_connected = w->sta_connected;
  sta_configured = w->sta_configured;
  next_check = w->next_check_ms;
  if (wifi_started && now >= next_check) w->next_check_ms = now + 1000;
  if (w->lock != NULL) xSemaphoreGive(w->lock);
  if (!wifi_started) return;

  // STA state is event-driven (WIFI_EVENT_STA_CONNECTED / _DISCONNECTED).
  // Poll the driver at most once per second, and only while connected:
  // calling esp_wifi_sta_get_ap_info() while the STA is down makes the
  // driver print "Haven't to connect to a suitable AP now!" on EVERY call.
  if (now < next_check) return;

  if (sta_connected) {
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
      if (w->lock != NULL) xSemaphoreTake(w->lock, portMAX_DELAY);
      w->rssi = (int8_t)ap.rssi;
      w->backoff_ms = 0;
      if (w->lock != NULL) xSemaphoreGive(w->lock);
    }
    return;
  }
  if (!sta_configured) return;

  // Reconnect with exponential backoff (2 s doubling up to 60 s); log only
  // the first retry of each disconnect episode.
  bool retry_now = false;
  bool log_first = false;
  uint32_t new_backoff = 0;
  if (w->lock != NULL) xSemaphoreTake(w->lock, portMAX_DELAY);
  if (now >= w->next_retry_ms) {
    if (w->backoff_ms == 0) {
      w->backoff_ms = 2000;
      log_first = true;
    }
    w->next_retry_ms = now + w->backoff_ms;
    new_backoff = w->backoff_ms < 60000 ? w->backoff_ms * 2 : w->backoff_ms;
    w->backoff_ms = new_backoff;
    retry_now = true;
  }
  if (w->lock != NULL) xSemaphoreGive(w->lock);
  if (retry_now) {
    if (log_first) LOG_W("wifi", "STA down, retrying (backoff 2s doubling up to 60s)");
    esp_wifi_connect();
  }
}

bool wifi_mgr_sta_connected(wifi_mgr_t *w) {
  if (w == NULL) return false;
  bool v = false;
  if (w->lock != NULL) xSemaphoreTake(w->lock, portMAX_DELAY);
  v = w->sta_connected;
  if (w->lock != NULL) xSemaphoreGive(w->lock);
  return v;
}

bool wifi_mgr_ap_active(wifi_mgr_t *w) {
  if (w == NULL) return false;
  bool v = false;
  if (w->lock != NULL) xSemaphoreTake(w->lock, portMAX_DELAY);
  v = w->ap_active;
  if (w->lock != NULL) xSemaphoreGive(w->lock);
  return v;
}

int8_t wifi_mgr_rssi(wifi_mgr_t *w) {
  if (w == NULL) return 0;
  int8_t v = 0;
  if (w->lock != NULL) xSemaphoreTake(w->lock, portMAX_DELAY);
  v = w->sta_connected ? w->rssi : 0;
  if (w->lock != NULL) xSemaphoreGive(w->lock);
  return v;
}

void wifi_mgr_sta_ip(wifi_mgr_t *w, char *out, size_t cap) {
  if (out == NULL || cap == 0) return;
  out[0] = '\0';
  if (w == NULL) return;
  if (w->lock != NULL) xSemaphoreTake(w->lock, portMAX_DELAY);
  snprintf(out, cap, "%s", w->sta_ip);
  if (w->lock != NULL) xSemaphoreGive(w->lock);
}