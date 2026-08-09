// ota_rollback.h -- OTA rollback detection (C).
// Pure C with no ESP-IDF dependencies so it can be unit-tested on the host.
// The ESP-IDF layer converts its partition states into ota_img_state_t and
// feeds them to ota_rollback_detect().
#ifndef OTA_ROLLBACK_H
#define OTA_ROLLBACK_H

#include <stdbool.h>

// Mirrors esp_ota_img_states_t without the ESP-IDF dependency.
typedef enum {
  OTA_IMG_UNDEFINED = 0,
  OTA_IMG_NEW,
  OTA_IMG_PENDING_VERIFY,
  OTA_IMG_VALID,
  OTA_IMG_INVALID,
  OTA_IMG_ABORTED
} ota_img_state_t;

// Inverted rollback logic: a new firmware is never assumed good -- it must
// boot and be marked VALID first; anything that crashed before that is rolled
// back by the bootloader. Detection uses only the image that survived:
// returns true when the running image is VALID, the previous reset was a
// crash (panic/watchdog), and the other OTA slot was rejected by the
// bootloader (INVALID or ABORTED).
// Pass OTA_IMG_UNDEFINED for a state that could not be determined.
bool ota_rollback_detect(ota_img_state_t running_state,
                         bool previous_reset_was_crash,
                         ota_img_state_t other_slot_state);

#endif /* OTA_ROLLBACK_H */