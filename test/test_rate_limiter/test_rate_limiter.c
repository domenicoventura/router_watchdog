#include <unity.h>

#include "rate_limiter.h"

static void test_budget_three(void) {
  rate_limiter_t r;
  rate_limiter_init(&r, 3, 1000);
  uint32_t t = 0;
  TEST_ASSERT_TRUE(rate_limiter_allow(&r, t));
  TEST_ASSERT_TRUE(rate_limiter_allow(&r, t + 10));
  TEST_ASSERT_TRUE(rate_limiter_allow(&r, t + 20));
  TEST_ASSERT_FALSE(rate_limiter_allow(&r, t + 30));  // budget exhausted
  TEST_ASSERT_TRUE(rate_limiter_locked(&r, t + 30));
  TEST_ASSERT_EQUAL_INT(3, rate_limiter_used(&r, t + 30));
}

static void test_window_slides(void) {
  rate_limiter_t r;
  rate_limiter_init(&r, 3, 1000);
  uint32_t t = 0;
  rate_limiter_allow(&r, t);
  rate_limiter_allow(&r, t + 10);
  rate_limiter_allow(&r, t + 20);
  TEST_ASSERT_FALSE(rate_limiter_allow(&r, t + 30));

  t = 1001;  // first slot now outside the window
  TEST_ASSERT_FALSE(rate_limiter_locked(&r, t));  // after prune: 2 used
  TEST_ASSERT_TRUE(rate_limiter_allow(&r, t));
  TEST_ASSERT_EQUAL_INT(3, rate_limiter_used(&r, t));
}

static void test_lockout_ends_ms(void) {
  rate_limiter_t r;
  rate_limiter_init(&r, 2, 5000);
  uint32_t t = 0;
  rate_limiter_allow(&r, t);
  rate_limiter_allow(&r, t + 100);
  TEST_ASSERT_TRUE(rate_limiter_locked(&r, t + 200));
  TEST_ASSERT_EQUAL_INT(5000, rate_limiter_lockout_ends(&r, t + 200));
}

static void test_reset(void) {
  rate_limiter_t r;
  rate_limiter_init(&r, 2, 1000);
  uint32_t t = 0;
  rate_limiter_allow(&r, t);
  rate_limiter_allow(&r, t + 1);
  TEST_ASSERT_TRUE(rate_limiter_locked(&r, t + 2));
  rate_limiter_reset(&r);
  TEST_ASSERT_FALSE(rate_limiter_locked(&r, t + 2));
  TEST_ASSERT_TRUE(rate_limiter_allow(&r, t + 3));
}

static void test_set_limits_resets(void) {
  rate_limiter_t r;
  rate_limiter_init(&r, 2, 1000);
  uint32_t t = 0;
  rate_limiter_allow(&r, t);
  rate_limiter_allow(&r, t + 1);
  TEST_ASSERT_TRUE(rate_limiter_locked(&r, t + 2));
  rate_limiter_set_limits(&r, 5, 60000);
  TEST_ASSERT_FALSE(rate_limiter_locked(&r, t + 2));
  TEST_ASSERT_EQUAL_INT(0, rate_limiter_used(&r, t + 2));
}

static void test_max_reboots_1(void) {
  rate_limiter_t r;
  rate_limiter_init(&r, 1, 60000);
  uint32_t t = 0;
  TEST_ASSERT_TRUE(rate_limiter_allow(&r, t));
  TEST_ASSERT_FALSE(rate_limiter_allow(&r, t + 1));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_budget_three);
  RUN_TEST(test_window_slides);
  RUN_TEST(test_lockout_ends_ms);
  RUN_TEST(test_reset);
  RUN_TEST(test_set_limits_resets);
  RUN_TEST(test_max_reboots_1);
  return UNITY_END();
}
