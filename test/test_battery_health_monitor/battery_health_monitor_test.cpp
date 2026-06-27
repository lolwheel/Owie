#include "battery_health_monitor.h"

#include <unity.h>

#include <memory>

std::unique_ptr<BatteryHealthMonitor> monitor;

void setUp(void) { monitor.reset(new BatteryHealthMonitor()); }

void testNewBatteryModelOnlySoh() {
  monitor->setNominalCapacityAh(4.5f);
  monitor->update(0.0f, 50.0f, 25.0f, 1000);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 100.0f, monitor->getStateOfHealth());
}

void testCycleCountIncrementsOnFullDischarge() {
  monitor->setNominalCapacityAh(1.0f);
  for (int32_t t = 1000; t <= 3601000; t += 1000) {
    monitor->update(1.0f, 50.0f, 25.0f, t);
  }
  TEST_ASSERT_EQUAL_UINT32(1, monitor->getCycleCount());
}

void testCycleAgingReducesSoh() {
  monitor->setNominalCapacityAh(1.0f);
  for (uint32_t cycle = 0; cycle < 200; cycle++) {
    for (int32_t t = 1; t <= 3601000; t += 1000) {
      const int32_t now = static_cast<int32_t>(cycle * 3601000 + t);
      monitor->update(1.0f, 50.0f, 25.0f, now);
    }
  }
  TEST_ASSERT_FLOAT_WITHIN(2.0f, 94.0f, monitor->getStateOfHealth());
}

void testTemperatureStressReducesSoh() {
  monitor->setNominalCapacityAh(4.5f);
  for (int32_t t = 1000; t <= 3600000; t += 1000) {
    monitor->update(0.0f, 50.0f, 50.0f, t);
  }
  TEST_ASSERT_LESS_THAN(100.0f, monitor->getStateOfHealth());
}

void testCapacityMeasurementCompletes() {
  monitor->setNominalCapacityAh(10.0f);
  monitor->update(0.0f, 96.0f, 25.0f, 1000);
  for (int32_t t = 2000; t <= 32402000; t += 1000) {
    monitor->update(1.0f, 50.0f, 25.0f, t);
  }
  monitor->update(1.0f, 5.0f, 25.0f, 32403000);
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 9.0f, monitor->getActualCapacityAh());
  TEST_ASSERT_FLOAT_WITHIN(3.0f, 94.0f, monitor->getStateOfHealth());
}

void testHealthLabels() {
  TEST_ASSERT_EQUAL_STRING("Good", BatteryHealthMonitor::healthLabelForSoh(90.0f));
  TEST_ASSERT_EQUAL_STRING("Normal Degradation",
                           BatteryHealthMonitor::healthLabelForSoh(80.0f));
  TEST_ASSERT_EQUAL_STRING("Service Recommended",
                           BatteryHealthMonitor::healthLabelForSoh(70.0f));
  TEST_ASSERT_EQUAL_STRING("Replace Battery",
                           BatteryHealthMonitor::healthLabelForSoh(60.0f));
}

void testBatteryHealthPacketFields() {
  monitor->setNominalCapacityAh(4.5f);
  monitor->update(0.0f, 50.0f, 25.0f, 1000);
  const BatteryHealthPacket packet = monitor->getPacket();
  TEST_ASSERT_EQUAL_UINT32(0, packet.cycleCount);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 100.0f, packet.stateOfHealth);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 4.5f, packet.nominalCapacityAh);
}

int main(int argc, char** argv) {
  UNITY_BEGIN();
  RUN_TEST(testNewBatteryModelOnlySoh);
  RUN_TEST(testCycleCountIncrementsOnFullDischarge);
  RUN_TEST(testCycleAgingReducesSoh);
  RUN_TEST(testTemperatureStressReducesSoh);
  RUN_TEST(testCapacityMeasurementCompletes);
  RUN_TEST(testHealthLabels);
  RUN_TEST(testBatteryHealthPacketFields);
  UNITY_END();

  return 0;
}
