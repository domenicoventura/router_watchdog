#include <unity.h>

#include "button_machine.h"

static button_machine_t b;
static uint32_t t = 0;

static void fresh(void) {
  button_machine_init(&b);
  button_machine_set_thresholds(&b, 3000, 10000, 1000, 30, 60);
  t = 0;
}

// press at t+1, debounced at ~t+31; release at `rel`, debounced at rel+30
static void press_release(uint32_t rel) {
  button_machine_update(&b, false, t);
  button_machine_update(&b, true, t + 1);
  button_machine_update(&b, true, t + 40);
  button_machine_update(&b, false, t + rel);
  button_machine_update(&b, false, t + rel + 40);
}

static void test_short_press(void) {
  fresh();
  press_release(500);
  TEST_ASSERT_EQUAL_INT(BTN_SHORT_PRESS, (int)button_machine_take_event(&b));
  TEST_ASSERT_EQUAL_INT(BTN_NONE, (int)button_machine_take_event(&b));
}

static void test_long_press(void) {
  fresh();
  press_release(3500);
  TEST_ASSERT_EQUAL_INT(BTN_LONG_PRESS, (int)button_machine_take_event(&b));
}

static void test_very_long_press(void) {
  fresh();
  press_release(10100);
  TEST_ASSERT_EQUAL_INT(BTN_VERY_LONG_PRESS, (int)button_machine_take_event(&b));
}

static void test_mid_length_ignored(void) {
  fresh();
  press_release(1500);  // 1.5 s: too long for a tap, too short for reboot
  TEST_ASSERT_EQUAL_INT(BTN_NONE, (int)button_machine_take_event(&b));
}

static void test_noise_ignored(void) {
  fresh();
  button_machine_update(&b, true, t + 1);
  button_machine_update(&b, false, t + 5);   // bounce
  button_machine_update(&b, true, t + 9);
  button_machine_update(&b, false, t + 20);  // settles released
  button_machine_update(&b, false, t + 60);
  TEST_ASSERT_EQUAL_INT(BTN_NONE, (int)button_machine_take_event(&b));
}

static void test_stuck_button_never_fires(void) {
  fresh();
  for (int i = 1; i <= 20000; i += 50) {
    button_machine_update(&b, true, t + i);
  }
  TEST_ASSERT_EQUAL_INT(BTN_NONE, (int)button_machine_take_event(&b));
}

static void test_release_bounce_single_event(void) {
  fresh();
  press_release(500);
  // bounce after release
  button_machine_update(&b, true, t + 560);
  button_machine_update(&b, true, t + 570);
  button_machine_update(&b, false, t + 700);
  button_machine_update(&b, false, t + 760);
  TEST_ASSERT_EQUAL_INT(BTN_SHORT_PRESS, (int)button_machine_take_event(&b));
  TEST_ASSERT_EQUAL_INT(BTN_NONE, (int)button_machine_take_event(&b));
}

static void test_back_to_back_presses(void) {
  fresh();
  press_release(200);
  TEST_ASSERT_EQUAL_INT(BTN_SHORT_PRESS, (int)button_machine_take_event(&b));
  press_release(3400);
  TEST_ASSERT_EQUAL_INT(BTN_LONG_PRESS, (int)button_machine_take_event(&b));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_short_press);
  RUN_TEST(test_long_press);
  RUN_TEST(test_very_long_press);
  RUN_TEST(test_mid_length_ignored);
  RUN_TEST(test_noise_ignored);
  RUN_TEST(test_stuck_button_never_fires);
  RUN_TEST(test_release_bounce_single_event);
  RUN_TEST(test_back_to_back_presses);
  return UNITY_END();
}
