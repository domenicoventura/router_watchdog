#include <unity.h>

#include <string.h>

#include "config_model.h"
#include "watchdog_engine.h"

static watchdog_engine_t eng;
static watchdog_config_t cfg;
static uint32_t t = 100000;

static void setup_cfg(void) {
  memset(&cfg, 0, sizeof(cfg));
  cfg.enabled = true;
  cfg.mode_all = true;
  cfg.interval_ms = 10000;
  cfg.timeout_ms = 2000;
  cfg.failure_threshold = 6;
  cfg.success_threshold = 3;
  cfg.confirm_failures = 2;
  cfg.boot_grace_ms = 120000;
  cfg.power_off_ms = 10000;
  cfg.max_reboots = 3;
  cfg.window_ms = 3600000;
  cfg.probe_count = 1;
  strcpy(cfg.probes[0].target, "192.168.1.1");
  wd_set_config(&eng, &cfg);
}

static void fails(int n) {
  for (int i = 0; i < n; i++) {
    t += 10000;
    wd_probe_cycle(&eng, false, t);
  }
}
static void success(int n) {
  for (int i = 0; i < n; i++) {
    t += 10000;
    wd_probe_cycle(&eng, true, t);
  }
}
static void complete_cycle(void) {
  wd_power_cycle_started(&eng, t += 1000);
  wd_power_on_completed(&eng, t += cfg.power_off_ms);
  wd_tick(&eng, t += cfg.boot_grace_ms);
}

static void test_one_failure_stays_healthy(void) {
  setup_cfg();
  wd_probe_cycle(&eng, false, t += 10000);
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
  TEST_ASSERT_EQUAL_INT(1, wd_failures(&eng));
}

static void test_five_failures_still_healthy(void) {
  setup_cfg();
  fails(5);
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
}

static void test_six_failures_suspect(void) {
  setup_cfg();
  fails(6);
  TEST_ASSERT_EQUAL_INT(WD_SUSPECT, (int)wd_state(&eng));
}

static void test_eight_failures_triggers_cycle(void) {
  setup_cfg();
  fails(8);
  TEST_ASSERT_EQUAL_INT(WD_CYCLE_ACTIVE, (int)wd_state(&eng));
  TEST_ASSERT_TRUE(wd_cycle_requested(&eng));
  TEST_ASSERT_FALSE(wd_accepts_probes(&eng));
}

static void test_single_timeout_never_triggers(void) {
  setup_cfg();
  fails(1);
  success(1);
  fails(1);
  success(1);
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
  TEST_ASSERT_FALSE(wd_cycle_requested(&eng));
}

static void test_success_resets_failure_counter(void) {
  setup_cfg();
  fails(5);
  success(1);
  TEST_ASSERT_EQUAL_INT(0, wd_failures(&eng));
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
  fails(8);
  TEST_ASSERT_EQUAL_INT(WD_CYCLE_ACTIVE, (int)wd_state(&eng));
}

static void test_full_recovery_flow(void) {
  setup_cfg();
  fails(8);
  TEST_ASSERT_EQUAL_INT(WD_CYCLE_ACTIVE, (int)wd_state(&eng));

  complete_cycle();
  TEST_ASSERT_EQUAL_INT(WD_RECOVERING, (int)wd_state(&eng));

  success(2);
  TEST_ASSERT_EQUAL_INT(WD_RECOVERING, (int)wd_state(&eng));
  success(1);  // 3 consecutive successes -> recovered
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
  TEST_ASSERT_EQUAL_INT(0, wd_failures(&eng));
}

static void test_recovery_success_with_interruption(void) {
  setup_cfg();
  fails(8);
  complete_cycle();
  TEST_ASSERT_EQUAL_INT(WD_RECOVERING, (int)wd_state(&eng));
  success(2);
  wd_probe_cycle(&eng, false, t += 10000);  // one failure resets the streak
  TEST_ASSERT_EQUAL_INT(WD_RECOVERING, (int)wd_state(&eng));
  success(3);
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
}

static void test_recovery_failure_triggers_second_cycle(void) {
  setup_cfg();
  fails(8);
  complete_cycle();
  TEST_ASSERT_EQUAL_INT(WD_RECOVERING, (int)wd_state(&eng));
  fails(cfg.failure_threshold);  // target never came back
  TEST_ASSERT_EQUAL_INT(WD_CYCLE_ACTIVE, (int)wd_state(&eng));
  TEST_ASSERT_EQUAL_INT(2, wd_reboots_in_window(&eng, t));
}

static void test_grace_waits_boot_grace(void) {
  setup_cfg();
  fails(8);
  wd_power_cycle_started(&eng, t += 1000);
  wd_power_on_completed(&eng, t += cfg.power_off_ms);
  TEST_ASSERT_EQUAL_INT(WD_GRACE, (int)wd_state(&eng));
  TEST_ASSERT_TRUE(wd_grace_remaining(&eng, t) > 0);
  TEST_ASSERT_FALSE(wd_accepts_probes(&eng));  // no probing during grace

  wd_tick(&eng, t + cfg.boot_grace_ms - 1);
  TEST_ASSERT_EQUAL_INT(WD_GRACE, (int)wd_state(&eng));
  wd_tick(&eng, t + cfg.boot_grace_ms);
  TEST_ASSERT_EQUAL_INT(WD_RECOVERING, (int)wd_state(&eng));
  TEST_ASSERT_TRUE(wd_accepts_probes(&eng));
}

static void test_rate_limit_reboots_1_2_3_allowed(void) {
  setup_cfg();
  fails(8);
  complete_cycle();
  fails(cfg.failure_threshold);  // recovery failed -> cycle 2
  TEST_ASSERT_EQUAL_INT(WD_CYCLE_ACTIVE, (int)wd_state(&eng));
  TEST_ASSERT_EQUAL_INT(2, wd_reboots_in_window(&eng, t));

  complete_cycle();
  fails(cfg.failure_threshold);  // recovery failed -> cycle 3
  TEST_ASSERT_EQUAL_INT(WD_CYCLE_ACTIVE, (int)wd_state(&eng));
  TEST_ASSERT_EQUAL_INT(3, wd_reboots_in_window(&eng, t));
}

static void test_fourth_reboot_locks_out(void) {
  setup_cfg();
  fails(8);
  complete_cycle();
  fails(cfg.failure_threshold);
  complete_cycle();
  fails(cfg.failure_threshold);
  complete_cycle();
  fails(cfg.failure_threshold);  // 4th attempt -> lockout
  TEST_ASSERT_EQUAL_INT(WD_LOCKOUT, (int)wd_state(&eng));
  TEST_ASSERT_TRUE(wd_locked(&eng, t));
  TEST_ASSERT_EQUAL_INT(3, wd_reboots_in_window(&eng, t));
  TEST_ASSERT_FALSE(wd_cycle_requested(&eng));
  TEST_ASSERT_FALSE(wd_accepts_probes(&eng));
}

static void test_window_expiry_unlocks_and_allows_again(void) {
  setup_cfg();
  fails(8);
  complete_cycle();
  fails(cfg.failure_threshold);
  complete_cycle();
  fails(cfg.failure_threshold);
  complete_cycle();
  fails(cfg.failure_threshold);
  TEST_ASSERT_EQUAL_INT(WD_LOCKOUT, (int)wd_state(&eng));

  t += cfg.window_ms + 1;  // window slides
  wd_tick(&eng, t);
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
  TEST_ASSERT_FALSE(wd_locked(&eng, t));
  TEST_ASSERT_TRUE(wd_accepts_probes(&eng));

  fails(8);  // can cycle again
  TEST_ASSERT_EQUAL_INT(WD_CYCLE_ACTIVE, (int)wd_state(&eng));
}

static void test_lockout_manual_clear(void) {
  setup_cfg();
  fails(8);
  complete_cycle();
  fails(cfg.failure_threshold);
  complete_cycle();
  fails(cfg.failure_threshold);
  complete_cycle();
  fails(cfg.failure_threshold);
  TEST_ASSERT_EQUAL_INT(WD_LOCKOUT, (int)wd_state(&eng));

  wd_clear_lockout(&eng, t);
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
  TEST_ASSERT_FALSE(wd_locked(&eng, t));
}

static void test_manual_pause_suppresses(void) {
  setup_cfg();
  wd_pause(&eng, t += 1000);
  TEST_ASSERT_EQUAL_INT(WD_PAUSED, (int)wd_state(&eng));
  TEST_ASSERT_FALSE(wd_accepts_probes(&eng));
  fails(8);  // ignored while paused
  TEST_ASSERT_EQUAL_INT(WD_PAUSED, (int)wd_state(&eng));
  TEST_ASSERT_EQUAL_INT(0, wd_failures(&eng));
  wd_resume(&eng, t += 1000);
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
  fails(8);
  TEST_ASSERT_EQUAL_INT(WD_CYCLE_ACTIVE, (int)wd_state(&eng));
}

static void test_disabled_ignores_everything(void) {
  setup_cfg();
  cfg.enabled = false;
  wd_set_config(&eng, &cfg);
  fails(50);
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
  TEST_ASSERT_EQUAL_INT(0, wd_failures(&eng));
  TEST_ASSERT_FALSE(wd_accepts_probes(&eng));
  TEST_ASSERT_FALSE(wd_cycle_requested(&eng));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_one_failure_stays_healthy);
  RUN_TEST(test_five_failures_still_healthy);
  RUN_TEST(test_six_failures_suspect);
  RUN_TEST(test_eight_failures_triggers_cycle);
  RUN_TEST(test_single_timeout_never_triggers);
  RUN_TEST(test_success_resets_failure_counter);
  RUN_TEST(test_full_recovery_flow);
  RUN_TEST(test_recovery_success_with_interruption);
  RUN_TEST(test_recovery_failure_triggers_second_cycle);
  RUN_TEST(test_grace_waits_boot_grace);
  RUN_TEST(test_rate_limit_reboots_1_2_3_allowed);
  RUN_TEST(test_fourth_reboot_locks_out);
  RUN_TEST(test_window_expiry_unlocks_and_allows_again);
  RUN_TEST(test_lockout_manual_clear);
  RUN_TEST(test_manual_pause_suppresses);
  RUN_TEST(test_disabled_ignores_everything);
  return UNITY_END();
}
