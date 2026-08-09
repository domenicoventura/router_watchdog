#include <unity.h>

#include "relay_machine.h"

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

static fake_driver_t drv;
static relay_machine_t m;
static uint32_t t = 0;

static void fresh(void) {
  drv.iface.set_output = fake_set_output;
  drv.last = false;
  drv.writes = 0;
  relay_machine_init(&m);
  relay_machine_set_driver(&m, &drv.iface);
  relay_machine_set_timings(&m, 10000, 150);
  t = 0;
}

static void test_initial_state(void) {
  fresh();
  relay_machine_set_initial(&m, true);
  TEST_ASSERT_TRUE(relay_machine_output_on(&m));
  TEST_ASSERT_EQUAL_INT(RELAY_ON, (int)relay_machine_state(&m));
  TEST_ASSERT_EQUAL_INT(1, drv.writes);
  TEST_ASSERT_TRUE(drv.last);
  TEST_ASSERT_FALSE(relay_machine_busy(&m));
}

static void test_manual_set_with_settle(void) {
  fresh();
  relay_machine_set_initial(&m, true);
  TEST_ASSERT_TRUE(relay_machine_set_relay(&m, false, t));
  TEST_ASSERT_FALSE(relay_machine_output_on(&m));
  TEST_ASSERT_EQUAL_INT(RELAY_TRANSITIONING, (int)relay_machine_state(&m));
  TEST_ASSERT_FALSE(drv.last);

  relay_machine_tick(&m, t + 149);
  TEST_ASSERT_EQUAL_INT(RELAY_TRANSITIONING, (int)relay_machine_state(&m));
  relay_machine_tick(&m, t + 150);
  TEST_ASSERT_EQUAL_INT(RELAY_OFF, (int)relay_machine_state(&m));
}

static void test_toggle(void) {
  fresh();
  relay_machine_set_initial(&m, true);
  TEST_ASSERT_TRUE(relay_machine_toggle(&m, t));
  TEST_ASSERT_FALSE(relay_machine_output_on(&m));
  relay_machine_tick(&m, t + 150);
  TEST_ASSERT_TRUE(relay_machine_toggle(&m, t + 150));
  TEST_ASSERT_TRUE(relay_machine_output_on(&m));
  relay_machine_tick(&m, t + 300);
  TEST_ASSERT_EQUAL_INT(RELAY_ON, (int)relay_machine_state(&m));
}

static void test_reboot_cycle_timing(void) {
  fresh();
  relay_machine_set_initial(&m, true);
  TEST_ASSERT_TRUE(relay_machine_request_reboot(&m, t));
  TEST_ASSERT_TRUE(relay_machine_busy(&m));
  TEST_ASSERT_FALSE(relay_machine_output_on(&m));
  TEST_ASSERT_EQUAL_INT(REBOOT_POWER_OFF, (int)relay_machine_phase(&m));
  TEST_ASSERT_EQUAL_INT(10000, relay_machine_phase_remaining(&m, t));
  TEST_ASSERT_EQUAL_INT(5000, relay_machine_phase_remaining(&m, t + 5000));

  relay_machine_tick(&m, t + 10000);  // power off done -> power on
  TEST_ASSERT_TRUE(relay_machine_output_on(&m));
  TEST_ASSERT_EQUAL_INT(REBOOT_POWER_ON, (int)relay_machine_phase(&m));
  TEST_ASSERT_EQUAL_INT(150, relay_machine_phase_remaining(&m, t + 10000));

  relay_machine_tick(&m, t + 10000 + 150);  // settle -> idle
  TEST_ASSERT_FALSE(relay_machine_busy(&m));
  TEST_ASSERT_EQUAL_INT(RELAY_ON, (int)relay_machine_state(&m));
  TEST_ASSERT_TRUE(relay_machine_take_completed(&m));
  TEST_ASSERT_FALSE(relay_machine_take_completed(&m));  // edge flag consumed once
}

static void test_busy_rejects_all_manual(void) {
  fresh();
  relay_machine_set_initial(&m, true);
  relay_machine_request_reboot(&m, t);
  TEST_ASSERT_FALSE(relay_machine_set_relay(&m, true, t + 100));
  TEST_ASSERT_FALSE(relay_machine_set_relay(&m, false, t + 100));
  TEST_ASSERT_FALSE(relay_machine_toggle(&m, t + 100));
  TEST_ASSERT_FALSE(relay_machine_request_reboot(&m, t + 100));  // no double timers
  TEST_ASSERT_EQUAL_INT(REBOOT_POWER_OFF, (int)relay_machine_phase(&m));
}

static void test_noop_when_same_state(void) {
  fresh();
  relay_machine_set_initial(&m, true);
  TEST_ASSERT_TRUE(relay_machine_set_relay(&m, true, t));
  TEST_ASSERT_EQUAL_INT(1, drv.writes);  // no GPIO write for a no-op
  TEST_ASSERT_EQUAL_INT(RELAY_ON, (int)relay_machine_state(&m));
}

static void test_custom_power_off_duration(void) {
  fresh();
  relay_machine_set_timings(&m, 3000, 100);
  relay_machine_set_initial(&m, true);
  relay_machine_request_reboot(&m, t);
  relay_machine_tick(&m, t + 2999);
  TEST_ASSERT_EQUAL_INT(REBOOT_POWER_OFF, (int)relay_machine_phase(&m));
  relay_machine_tick(&m, t + 3000);
  TEST_ASSERT_EQUAL_INT(REBOOT_POWER_ON, (int)relay_machine_phase(&m));
  relay_machine_tick(&m, t + 3100);
  TEST_ASSERT_FALSE(relay_machine_busy(&m));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(test_initial_state);
  RUN_TEST(test_manual_set_with_settle);
  RUN_TEST(test_toggle);
  RUN_TEST(test_reboot_cycle_timing);
  RUN_TEST(test_busy_rejects_all_manual);
  RUN_TEST(test_noop_when_same_state);
  RUN_TEST(test_custom_power_off_duration);
  return UNITY_END();
}
