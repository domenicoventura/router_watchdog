#include "time_mgr.h"

#include "esp_sntp.h"
#include "esp_timer.h"

void time_mgr_init(void) {
  esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
  esp_sntp_setservername(0, "pool.ntp.org");
  esp_sntp_setservername(1, "time.google.com");
  esp_sntp_init();
}

bool time_mgr_synced(void) {
  time_t now = time(NULL);
  return now > 1600000000;  // sanity: >= 2020
}

uint32_t time_mgr_wall(void) {
  time_t now = time(NULL);
  return now > 1600000000 ? (uint32_t)now : 0;
}
