// esp_identity.h -- stable identity derived from the chip MAC address.
// The default SoftAP SSID/password are derived (documented), never hard-coded.
#ifndef ESP_IDENTITY_H
#define ESP_IDENTITY_H

#include <stddef.h>
#include <stdint.h>

// "AABBCCDDEEFF" (lowercase).
void esp_mac_str(char *out, size_t n);
// Low 24 bits of the MAC, used for the stable SSID suffix.
uint32_t mac_suffix(void);
// Default SoftAP password: "NR" + 8 hex chars of the MAC (stable per device).
void derive_default_ap_password(char *out, size_t n);
// Default SoftAP SSID: AP_BASE_SSID + 4 hex chars.
void derive_default_ap_ssid(char *out, size_t n);
// Human-readable reset reason.
const char *reset_reason_str(void);

#endif /* ESP_IDENTITY_H */
