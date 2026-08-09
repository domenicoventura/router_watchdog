#include <unity.h>

#include "led_machine.h"

static void test_solid(void) {
  led_machine_t l;
  led_machine_init(&l);
  led_machine_set_pattern(&l, LED_SOLID_ON);
  TEST_ASSERT_TRUE(led_machine_output(&l, 0));
  TEST_ASSERT_TRUE(led_machine_output(&l, 123456));
  led_machine_set_pattern(&l, LED_SOLID_OFF);
  TEST_ASSERT_FALSE(led_machine_output(&l, 0));
  TEST_ASSERT_FALSE(led_machine_output(&l, 999999));
}

static void test_slow_blink(void) {
  led_machine_t l;
  led_machine_init(&l);
  led_machine_set_pattern(&l, LED_SLOW_BLINK);
  TEST_ASSERT_TRUE(led_machine_output(&l, 0));
  TEST_ASSERT_TRUE(led_machine_output(&l, 999));
  TEST_ASSERT_FALSE(led_machine_output(&l, 1000));
  TEST_ASSERT_TRUE(led_machine_output(&l, 2000));  // wraps every 2 s
}

static void test_fast_blink(void) {
  led_machine_t l;
  led_machine_init(&l);
  led_machine_set_pattern(&l, LED_FAST_BLINK);
  TEST_ASSERT_TRUE(led_machine_output(&l, 0));
  TEST_ASSERT_FALSE(led_machine_output(&l, 200));
  TEST_ASSERT_TRUE(led_machine_output(&l, 400));
}

static void test_double_blink(void) {
  led_machine_t l;
  led_machine_init(&l);
  led_machine_set_pattern(&l, LED_DOUBLE_BLINK);
  TEST_ASSERT_TRUE(led_machine_output(&l, 50));
  TEST_ASSERT_FALSE(led_machine_output(&l, 200));
  TEST_ASSERT_TRUE(led_machine_output(&l, 400));
  TEST_ASSERT_FALSE(led_machine_output(&l, 600));
  TEST_ASSERT_FALSE(led_machine_output(&l, 1699));
}

static void test_triple_blink(void) {
  led_machine_t l;
  led_machine_init(&l);
  led_machine_set_pattern(&l, LED_TRIPLE_BLINK);
  TEST_ASSERT_TRUE(led_machine_output(&l, 50));
  TEST_ASSERT_FALSE(led_machine_output(&l, 150));
  TEST_ASSERT_TRUE(led_machine_output(&l, 300));
  TEST_ASSERT_TRUE(led_machine_output(&l, 600));
  TEST_ASSERT_FALSE(led_machine_output(&l, 1000));
}

static void test_never_blocks(void) {
  led_machine_t l;
  led_machine_init(&l);
  led_machine_set_pattern(&l, LED_DOUBLE_BLINK);
  for (uint32_t i = 0; i < 100000; i += 997) {
    (void)led_machine_output(&l, i);
  }
  TEST_ASSERT_TRUE(true);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_solid);
  RUN_TEST(test_slow_blink);
  RUN_TEST(test_fast_blink);
  RUN_TEST(test_double_blink);
  RUN_TEST(test_triple_blink);
  RUN_TEST(test_never_blocks);
  return UNITY_END();
}
