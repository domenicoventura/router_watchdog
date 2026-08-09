#include <unity.h>

#include <stdio.h>

#include "ota_rollback.h"

// A rollback is only reported when the surviving image is VALID, the previous
// reset was a crash, and the other slot was rejected by the bootloader.
static void test_exhaustive_truth_table(void) {
  for (int r = OTA_IMG_UNDEFINED; r <= OTA_IMG_ABORTED; r++) {
    for (int crash = 0; crash <= 1; crash++) {
      for (int o = OTA_IMG_UNDEFINED; o <= OTA_IMG_ABORTED; o++) {
        bool expected = (r == OTA_IMG_VALID) && (crash == 1) &&
                        (o == OTA_IMG_INVALID || o == OTA_IMG_ABORTED);
        char label[64];
        snprintf(label, sizeof(label), "run=%d crash=%d other=%d", r, crash, o);
        TEST_ASSERT_EQUAL_INT_MESSAGE(expected, ota_rollback_detect((ota_img_state_t)r, crash != 0, (ota_img_state_t)o), label);
      }
    }
  }
}

static void test_nominal_rollback(void) {
  // crash.bin (other slot) crashed after boot -> bootloader aborted it.
  TEST_ASSERT_TRUE(ota_rollback_detect(OTA_IMG_VALID, true, OTA_IMG_ABORTED));
  TEST_ASSERT_TRUE(ota_rollback_detect(OTA_IMG_VALID, true, OTA_IMG_INVALID));
}

static void test_normal_boot_is_not_a_rollback(void) {
  // Graceful resets (SW reboot, power-on) never indicate a failed image.
  TEST_ASSERT_FALSE(ota_rollback_detect(OTA_IMG_VALID, false, OTA_IMG_ABORTED));
  TEST_ASSERT_FALSE(ota_rollback_detect(OTA_IMG_VALID, false, OTA_IMG_VALID));
}

static void test_fresh_image_is_not_a_rollback(void) {
  // A newly uploaded image boots as PENDING_VERIFY -- not a rollback, and it
  // must not be reported even if the previous reset was a crash.
  TEST_ASSERT_FALSE(ota_rollback_detect(OTA_IMG_PENDING_VERIFY, true, OTA_IMG_ABORTED));
  TEST_ASSERT_FALSE(ota_rollback_detect(OTA_IMG_NEW, true, OTA_IMG_ABORTED));
  TEST_ASSERT_FALSE(ota_rollback_detect(OTA_IMG_UNDEFINED, true, OTA_IMG_ABORTED));
}

static void test_other_slot_still_valid_is_not_a_rollback(void) {
  // Serial re-flash while the other slot remains VALID.
  TEST_ASSERT_FALSE(ota_rollback_detect(OTA_IMG_VALID, true, OTA_IMG_VALID));
  TEST_ASSERT_FALSE(ota_rollback_detect(OTA_IMG_VALID, true, OTA_IMG_PENDING_VERIFY));
  TEST_ASSERT_FALSE(ota_rollback_detect(OTA_IMG_VALID, true, OTA_IMG_NEW));
}

static void test_unknown_other_state_is_safe(void) {
  // Other slot not found / state unreadable -> OTA_IMG_UNDEFINED, no report.
  TEST_ASSERT_FALSE(ota_rollback_detect(OTA_IMG_VALID, true, OTA_IMG_UNDEFINED));
}

static void test_crash_of_the_running_slot_with_stale_abort(void) {
  // The valid image itself crashes later while a stale aborted image exists.
  // This is the known ambiguity: reported as a rollback.
  TEST_ASSERT_TRUE(ota_rollback_detect(OTA_IMG_VALID, true, OTA_IMG_ABORTED));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_exhaustive_truth_table);
  RUN_TEST(test_nominal_rollback);
  RUN_TEST(test_normal_boot_is_not_a_rollback);
  RUN_TEST(test_fresh_image_is_not_a_rollback);
  RUN_TEST(test_other_slot_still_valid_is_not_a_rollback);
  RUN_TEST(test_unknown_other_state_is_safe);
  RUN_TEST(test_crash_of_the_running_slot_with_stale_abort);
  return UNITY_END();
}