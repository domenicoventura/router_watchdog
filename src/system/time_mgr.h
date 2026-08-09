// time_mgr.h -- SNTP sync for readable logs only.
// All firmware timers use monotonic time (esp_timer); wall clock is cosmetic.
#ifndef TIME_MGR_H
#define TIME_MGR_H

#include <stdbool.h>
#include <stdint.h>

void time_mgr_init(void);
bool time_mgr_synced(void);
uint32_t time_mgr_wall(void);  // epoch seconds, 0 while unsynced

#endif /* TIME_MGR_H */
