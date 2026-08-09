// Fault injection / simulation tests: the whole watchdog loop (probe results ->
// engine -> relay power cycle -> grace -> recovery) is scripted with synthetic
// probe outcomes and a fake clock. No real network or hardware required.
#include <unity.h>

#include <string.h>

#include "config_model.h"
#include "relay_machine.h"
#include "watchdog_engine.h"

typedef struct {
  relay_driver_if_t iface;  // must be first
  bool last;
  int writes;
} fake_driver_t;

static void fake_set_output(relay_driver_if_t *self, bool on) {
  fake_driver_t *d = (fake_driver_t *)self;
  d->last = on;
  d->writes++;
}

static watchdog_engine_t eng;
static watchdog_config_t cfg;
static relay_machine_t relay;
static fake_driver_t drv;
static uint32_t t;

static void setup_system(void) {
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

  drv.iface.set_output = fake_set_output;
  drv.last = false;
  drv.writes = 0;

  wd_set_config(&eng, &cfg);
  relay_machine_init(&relay);
  relay_machine_set_driver(&relay, &drv.iface);
  relay_machine_set_timings(&relay, cfg.power_off_ms, 150);
  relay_machine_set_initial(&relay, true);
  t = 0;
}

// Drive the relay machine until idle, one step per 500 ms.
static void run_relay_to_idle(void) {
  uint32_t guard = 0;
  while (relay_machine_busy(&relay) && guard++ < 100) {
    t += 500;
    relay_machine_tick(&relay, t);
  }
  (void)relay_machine_take_completed(&relay);
}

static void feed_fails(int n) {
  for (int i = 0; i < n; i++) {
    t += 10000;
    wd_probe_cycle(&eng, false, t);
  }
}
static void feed_success(int n) {
  for (int i = 0; i < n; i++) {
    t += 10000;
    wd_probe_cycle(&eng, true, t);
  }
}

static void test_simulated_full_recovery(void) {
  setup_system();
  // 1. network dies -> consecutive failures
  feed_fails(8);
  TEST_ASSERT_TRUE(wd_cycle_requested(&eng));

  // 2. app executes the cycle through the relay machine
  wd_power_cycle_started(&eng, t + 1);
  TEST_ASSERT_TRUE(relay_machine_request_reboot(&relay, t));
  TEST_ASSERT_FALSE(drv.last);  // target powered off
  run_relay_to_idle();
  TEST_ASSERT_TRUE(drv.last);  // target powered back on

  // 3. grace, then the target comes back
  wd_power_on_completed(&eng, t);
  wd_tick(&eng, t + cfg.boot_grace_ms);
  TEST_ASSERT_EQUAL_INT(WD_RECOVERING, (int)wd_state(&eng));
  feed_success(3);
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
}

static void test_simulated_lockout_after_repeated_failures(void) {
  setup_system();
  for (int cycle = 0; cycle < 3; cycle++) {
    feed_fails(8);
    TEST_ASSERT_TRUE(wd_cycle_requested(&eng));
    wd_power_cycle_started(&eng, t + 1);
    relay_machine_request_reboot(&relay, t);
    run_relay_to_idle();
    wd_power_on_completed(&eng, t);
    wd_tick(&eng, t + cfg.boot_grace_ms);
    feed_fails(cfg.failure_threshold);  // target never comes back
  }
  TEST_ASSERT_EQUAL_INT(WD_LOCKOUT, (int)wd_state(&eng));
  TEST_ASSERT_FALSE(wd_cycle_requested(&eng));

  // window expires -> healthy again, cycle works again
  t += cfg.window_ms + 1;
  wd_tick(&eng, t);
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
}

static void test_simulated_manual_reboot_pauses_watchdog(void) {
  setup_system();
  feed_fails(5);  // building up but not yet triggering

  // user initiates a manual reboot
  wd_pause(&eng, t);
  TEST_ASSERT_TRUE(relay_machine_request_reboot(&relay, t));
  run_relay_to_idle();

  // watchdog is paused: failures are ignored
  feed_fails(8);
  TEST_ASSERT_EQUAL_INT(WD_PAUSED, (int)wd_state(&eng));
  TEST_ASSERT_FALSE(wd_cycle_requested(&eng));

  // after the boot grace the watchdog resumes with fresh counters
  wd_resume(&eng, t + cfg.boot_grace_ms);
  TEST_ASSERT_EQUAL_INT(WD_HEALTHY, (int)wd_state(&eng));
  feed_fails(8);
  TEST_ASSERT_TRUE(wd_cycle_requested(&eng));
}

static void test_simulated_single_timeout_no_reboot(void) {
  setup_system();
  feed_fails(1);
  feed_success(1);
  feed_fails(1);
  feed_success(1);
  TEST_ASSERT_FALSE(wd_cycle_requested(&eng));
  TEST_ASSERT_TRUE(drv.last);  // relay never moved
  TEST_ASSERT_EQUAL_INT(1, drv.writes);  // only the initial write
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_simulated_full_recovery);
  RUN_TEST(test_simulated_lockout_after_repeated_failures);
  RUN_TEST(test_simulated_manual_reboot_pauses_watchdog);
  RUN_TEST(test_simulated_single_timeout_no_reboot);
  return UNITY_END();
}
