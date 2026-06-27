#ifndef BATTERY_HEALTH_MONITOR_H
#define BATTERY_HEALTH_MONITOR_H

#include <stdint.h>

// Li-Ion pack nominal capacity (Ah). Tune per board/cell pack when confirmed.
static constexpr float kDefaultNominalCapacityAh = 4.5f;

#pragma pack(push, 1)
struct BatteryHealthPacket {
  uint32_t cycleCount;
  float stateOfHealth;
  float actualCapacityAh;
  float nominalCapacityAh;
  float cumulativeTempStress;
};
#pragma pack(pop)

class BatteryHealthMonitor {
 public:
  void setNominalCapacityAh(float nominalCapacityAh) {
    nominal_capacity_ah_ = nominalCapacityAh;
  }

  void loadFromNvs();
  void update(float currentAmps, float socPercent, float tempC, int32_t nowMillis);
  void flushToNvsIfDue(int32_t nowMillis);

  uint32_t getCycleCount() const { return cycle_count_; }
  float getStateOfHealth() const;
  float getActualCapacityAh() const { return actual_capacity_ah_; }
  float getNominalCapacityAh() const { return nominal_capacity_ah_; }
  float getCumulativeTempStress() const { return cumulative_temp_stress_; }

  BatteryHealthPacket getPacket() const;

  static const char* healthLabelForSoh(float sohPercent);

 private:
  void updateCycleCount(float currentAmps, float deltaTimeHours);
  void measureActualCapacity(float currentAmps, float socPercent,
                             float deltaTimeHours);
  void updateTempStress(float tempC, float deltaTimeHours);
  static float cycleAgingFactor(uint32_t cycles);
  float tempStressFactor() const;
  float calculateSohRatio() const;

  void saveCycleCountToNvs();
  void saveActualCapacityToNvs();
  void saveTempStressToNvs();
  void saveCumulativeDischargeToNvs();

  float nominal_capacity_ah_ = kDefaultNominalCapacityAh;
  uint32_t cycle_count_ = 0;
  float cumulative_discharge_ah_ = 0.0f;
  float actual_capacity_ah_ = 0.0f;
  float cumulative_temp_stress_ = 0.0f;

  bool measuring_capacity_ = false;
  float measured_ah_ = 0.0f;

  int32_t last_update_millis_ = -1;
  int32_t last_nvs_flush_millis_ = -1;
  bool cumulative_discharge_dirty_ = false;
  bool temp_stress_dirty_ = false;
};

#endif  // BATTERY_HEALTH_MONITOR_H
