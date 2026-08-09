// ota_rollback.c -- OTA rollback detection (C).
#include "ota_rollback.h"

bool ota_rollback_detect(ota_img_state_t running_state,
                         bool previous_reset_was_crash,
                         ota_img_state_t other_slot_state) {
  // A rollback only boots the old, previously-valid image; a freshly uploaded
  // one is PENDING_VERIFY until it marks itself valid.
  if (running_state != OTA_IMG_VALID) return false;
  // The run we replaced must have ended in a crash, not a graceful reset.
  if (!previous_reset_was_crash) return false;
  // And the other slot must have been rejected by the bootloader.
  return other_slot_state == OTA_IMG_INVALID || other_slot_state == OTA_IMG_ABORTED;
}