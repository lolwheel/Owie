#include "battery_health_monitor.h"

#include <algorithm>
#include <cmath>

#ifdef ARDUINO
#include <Preferences.h>
#endif

namespace {

constexpr float kDischargeDeadbandAmps = 0.5f;
constexpr float kSocFullThreshold = 95.0f;
constexpr float kSocEmptyThreshold = 10.0f;
constexpr float kTempStressThresholdC = 40.0f;
constexpr int32_t kNvsFlushIntervalMs = 60000;

#ifdef ARDUINO
constexpr char kBatteryNvsNamespace[] = "battery";
constexpr char kCyclesKey[] = "cycles";
constexpr char kCumulativeAhKey[] = "cumAh";
constexpr char kActualAhKey[] = "actualAh";
constexpr char kTempStressKey[] = "tempStress";
#endif

template <class T>
inline T clamp(T x, T lower, T upper) {
  return std::min(upper, std::max(x, lower));
}

}  // namespace

void BatteryHealthMonitor::loadFromNvs() {
#ifdef ARDUINO
  Preferences prefs;
  prefs.begin(kBatteryNvsNamespace, true);
  cycle_count_ = prefs.getUInt(kCyclesKey, 0);
  cumulative_discharge_ah_ = prefs.getFloat(kCumulativeAhKey, 0.0f);
  actual_capacity_ah_ = prefs.getFloat(kActualAhKey, 0.0f);
  cumulative_temp_stress_ = prefs.getFloat(kTempStressKey, 0.0f);
  prefs.end();
#endif
}

void BatteryHealthMonitor::update(float currentAmps, float socPercent, float tempC,
                                  int32_t nowMillis) {
  float deltaTimeHours = 0.0f;
  if (last_update_millis_ >= 0) {
    const int32_t deltaMillis = nowMillis - last_update_millis_;
    if (deltaMillis > 0) {
      deltaTimeHours = static_cast<float>(deltaMillis) / 3600000.0f;
    }
  }
  last_update_millis_ = nowMillis;

  if (deltaTimeHours <= 0.0f) {
    return;
  }

  updateCycleCount(currentAmps, deltaTimeHours);
  if (socPercent >= 0.0f) {
    measureActualCapacity(currentAmps, socPercent, deltaTimeHours);
  }
  updateTempStress(tempC, deltaTimeHours);
  flushToNvsIfDue(nowMillis);
}

void BatteryHealthMonitor::flushToNvsIfDue(int32_t nowMillis) {
  if (last_nvs_flush_millis_ < 0) {
    last_nvs_flush_millis_ = nowMillis;
    return;
  }
  if (nowMillis - last_nvs_flush_millis_ < kNvsFlushIntervalMs) {
    return;
  }
  last_nvs_flush_millis_ = nowMillis;
  if (cumulative_discharge_dirty_) {
    saveCumulativeDischargeToNvs();
    cumulative_discharge_dirty_ = false;
  }
  if (temp_stress_dirty_) {
    saveTempStressToNvs();
    temp_stress_dirty_ = false;
  }
}

void BatteryHealthMonitor::updateCycleCount(float currentAmps,
                                            float deltaTimeHours) {
  const float deltaAh = std::fabs(currentAmps) * deltaTimeHours;
  if (currentAmps > kDischargeDeadbandAmps) {
    cumulative_discharge_ah_ += deltaAh;
    cumulative_discharge_dirty_ = true;
  }

  if (nominal_capacity_ah_ <= 0.0f) {
    return;
  }

  const float newCycles = cumulative_discharge_ah_ / nominal_capacity_ah_;
  if (newCycles < 1.0f) {
    return;
  }

  cycle_count_ += static_cast<uint32_t>(newCycles);
  cumulative_discharge_ah_ =
      std::fmod(cumulative_discharge_ah_, nominal_capacity_ah_);
  saveCycleCountToNvs();
  cumulative_discharge_dirty_ = false;
}

void BatteryHealthMonitor::measureActualCapacity(float currentAmps, float soc,
                                                 float deltaTimeHours) {
  if (soc > kSocFullThreshold && !measuring_capacity_) {
    measuring_capacity_ = true;
    measured_ah_ = 0.0f;
  }

  if (measuring_capacity_ && currentAmps > kDischargeDeadbandAmps) {
    measured_ah_ += std::fabs(currentAmps) * deltaTimeHours;
  }

  if (!measuring_capacity_ || soc >= kSocEmptyThreshold) {
    return;
  }

  measuring_capacity_ = false;
  actual_capacity_ah_ = measured_ah_;
  saveActualCapacityToNvs();
}

void BatteryHealthMonitor::updateTempStress(float tempC, float deltaTimeHours) {
  if (tempC <= kTempStressThresholdC) {
    return;
  }
  const float stressDelta =
      (tempC - kTempStressThresholdC) * deltaTimeHours * 0.001f;
  cumulative_temp_stress_ += stressDelta;
  temp_stress_dirty_ = true;
}

float BatteryHealthMonitor::cycleAgingFactor(uint32_t cycles) {
  if (cycles <= 300) {
    return 1.0f - (cycles * 0.0003f);
  }
  if (cycles <= 700) {
    return 0.91f - ((cycles - 300) * 0.0005f);
  }
  return 0.71f - ((cycles - 700) * 0.0008f);
}

float BatteryHealthMonitor::tempStressFactor() const {
  return std::max(0.85f, 1.0f - cumulative_temp_stress_);
}

float BatteryHealthMonitor::calculateSohRatio() const {
  const float cycleFactor = cycleAgingFactor(cycle_count_);
  const float tempFactor = tempStressFactor();

  if (actual_capacity_ah_ > 0.0f && nominal_capacity_ah_ > 0.0f) {
    const float capacityRatio = actual_capacity_ah_ / nominal_capacity_ah_;
    return (capacityRatio * 0.60f) + (cycleFactor * 0.25f) + (tempFactor * 0.15f);
  }

  return (cycleFactor * 0.65f) + (tempFactor * 0.35f);
}

float BatteryHealthMonitor::getStateOfHealth() const {
  return clamp(calculateSohRatio() * 100.0f, 0.0f, 100.0f);
}

BatteryHealthPacket BatteryHealthMonitor::getPacket() const {
  BatteryHealthPacket packet = {};
  packet.cycleCount = cycle_count_;
  packet.stateOfHealth = getStateOfHealth();
  packet.actualCapacityAh = actual_capacity_ah_;
  packet.nominalCapacityAh = nominal_capacity_ah_;
  packet.cumulativeTempStress = cumulative_temp_stress_;
  return packet;
}

const char* BatteryHealthMonitor::healthLabelForSoh(float sohPercent) {
  if (sohPercent >= 85.0f) {
    return "Good";
  }
  if (sohPercent >= 75.0f) {
    return "Normal Degradation";
  }
  if (sohPercent >= 65.0f) {
    return "Service Recommended";
  }
  return "Replace Battery";
}

void BatteryHealthMonitor::saveCycleCountToNvs() {
#ifdef ARDUINO
  Preferences prefs;
  prefs.begin(kBatteryNvsNamespace, false);
  prefs.putUInt(kCyclesKey, cycle_count_);
  prefs.putFloat(kCumulativeAhKey, cumulative_discharge_ah_);
  prefs.end();
#endif
}

void BatteryHealthMonitor::saveCumulativeDischargeToNvs() {
#ifdef ARDUINO
  Preferences prefs;
  prefs.begin(kBatteryNvsNamespace, false);
  prefs.putFloat(kCumulativeAhKey, cumulative_discharge_ah_);
  prefs.end();
#endif
}

void BatteryHealthMonitor::saveActualCapacityToNvs() {
#ifdef ARDUINO
  Preferences prefs;
  prefs.begin(kBatteryNvsNamespace, false);
  prefs.putFloat(kActualAhKey, actual_capacity_ah_);
  prefs.end();
#endif
}

void BatteryHealthMonitor::saveTempStressToNvs() {
#ifdef ARDUINO
  Preferences prefs;
  prefs.begin(kBatteryNvsNamespace, false);
  prefs.putFloat(kTempStressKey, cumulative_temp_stress_);
  prefs.end();
#endif
}
