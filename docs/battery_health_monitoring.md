# Battery Health Monitoring — NexusBMS / NexusOwie

**Battery Chemistry:** Li-Ion (NMC/NCA)
**Storage:** ESP32 NVS (Non-Volatile Storage)
**BMS Data Available:** Pack voltage, cell-level voltage, current (A), state of charge (%), temperature

---

## Table of Contents

1. [Cycle Counting](#1-cycle-counting)
2. [State of Health Algorithm](#2-state-of-health-soh-algorithm)
   - [A. Capacity Fade](#a-capacity-fade-primary-factor)
   - [B. Cycle Aging Factor](#b-cycle-aging-factor)
   - [C. Temperature Stress Factor](#c-temperature-stress-factor)
3. [Final SoH Calculation](#3-final-soh-calculation)
4. [BLE Payload](#4-ble-payload-to-app)
5. [Health Thresholds (UI)](#5-health-thresholds-ui)
6. [NVS Write Strategy](#6-nvs-write-strategy)

---

## 1. Cycle Counting

A **cycle** is defined as **100% equivalent full charge throughput** — not a simple charge/discharge event. Partial charges accumulate fractionally. This matches how Apple and most OEMs define a battery cycle.

### How It Works

- Integrate **discharge current** over time (Ah)
- Every time the cumulative discharge equals the battery's nominal capacity → increment cycle count by 1
- Persist `cycleCount` and `cumulativeDischargeAh` to NVS

### Code

```cpp
// Call this every BMS poll interval (e.g., every 1 second)
void updateCycleCount(float currentAmps, float nominalCapacityAh) {
    float deltaTime_h = POLL_INTERVAL_S / 3600.0;
    float deltaAh = abs(currentAmps) * deltaTime_h;

    // Only count discharge current (negative = discharging), with 0.5A deadband
    if (currentAmps < -0.5) {
        cumulativeDischargeAh += deltaAh;
    }

    // Every full equivalent capacity discharged = 1 cycle
    float newCycles = cumulativeDischargeAh / nominalCapacityAh;
    if (newCycles >= 1.0) {
        cycleCount += (int)newCycles;
        cumulativeDischargeAh = fmod(cumulativeDischargeAh, nominalCapacityAh);
        saveCycleCountToNVS();
    }
}
```

### NVS Persistence

```cpp
#include <Preferences.h>
Preferences prefs;

void saveCycleCountToNVS() {
    prefs.begin("battery", false);
    prefs.putUInt("cycles", cycleCount);
    prefs.putFloat("cumAh", cumulativeDischargeAh);
    prefs.end();
}

void loadCycleCountFromNVS() {
    prefs.begin("battery", true);
    cycleCount   = prefs.getUInt("cycles", 0);
    cumulativeDischargeAh = prefs.getFloat("cumAh", 0.0);
    prefs.end();
}
```

> **⚠️ NVS Endurance Note:** ESP32 NVS has ~10,000 write cycles per key. Do **not** write every second. Only write when `cycleCount` increments, or batch-flush every 60 seconds.

---

## 2. State of Health (SoH) Algorithm

SoH is expressed as a percentage (0–100%) representing how much of the battery's original capacity remains usable. It is calculated from three factors:

| Factor | Weight (with measured capacity) | Weight (model-only) |
|---|---|---|
| Capacity Fade | 60% | — |
| Cycle Aging | 25% | 65% |
| Temperature Stress | 15% | 35% |

---

### A. Capacity Fade (Primary Factor)

Measures actual deliverable capacity by integrating discharge current across a full cycle (SOC 100% → ~10%).

```cpp
void measureActualCapacity(float currentAmps, float soc) {
    // Start measuring when battery is full
    if (soc > 95.0 && !measuringCapacity) {
        measuringCapacity = true;
        measuredAh = 0.0;
    }

    // Accumulate discharge Ah
    if (measuringCapacity && currentAmps < -0.5) {
        measuredAh += abs(currentAmps) * (POLL_INTERVAL_S / 3600.0);
    }

    // End measurement when battery is nearly empty
    if (measuringCapacity && soc < 10.0) {
        measuringCapacity = false;
        actualCapacityAh  = measuredAh;

        prefs.begin("battery", false);
        prefs.putFloat("actualAh", actualCapacityAh);
        prefs.end();
    }
}
```

**Example:** If your nominal pack is `20 Ah` and a full discharge only delivers `18 Ah`, capacity ratio = `18 / 20 = 0.90`.

---

### B. Cycle Aging Factor

NMC/NCA cells degrade roughly **0.03–0.05% per cycle** early in life, accelerating after ~300–500 cycles. This piecewise model matches published NMC degradation curves:

```cpp
float cycleAgingFactor(uint32_t cycles) {
    if (cycles <= 300)
        return 1.0 - (cycles * 0.0003);            // ~9% loss at 300 cycles
    else if (cycles <= 700)
        return 0.91 - ((cycles - 300) * 0.0005);   // accelerated phase
    else
        return 0.71 - ((cycles - 700) * 0.0008);   // rapid degradation phase
}
```

> **Tuning Note:** These constants should be adjusted to match your specific cell's datasheet cycle-life curve once available. Typical NMC target: 80% SoH at 500 cycles.

---

### C. Temperature Stress Factor

Sustained high temperatures cause permanent electrolyte and cathode degradation in Li-Ion cells. Tracks cumulative time above 40°C weighted by severity:

```cpp
void updateTempStress(float tempC) {
    if (tempC > 40.0) {
        // Stress accumulates proportional to excess temp × time
        float stressDelta = (tempC - 40.0) * (POLL_INTERVAL_S / 3600.0) * 0.001;
        cumulativeTempStress += stressDelta;

        // Persist periodically (e.g., every 60s)
    }
}

float tempStressFactor() {
    // Maximum 15% penalty from temperature stress
    return max(0.85f, 1.0f - cumulativeTempStress);
}
```

---

## 3. Final SoH Calculation

```cpp
float calculateSoH() {
    float capacityRatio = actualCapacityAh / nominalCapacityAh;
    float cycleFactor   = cycleAgingFactor(cycleCount);
    float tempFactor    = tempStressFactor();

    float soh;
    if (actualCapacityAh > 0) {
        // Measured capacity available — most accurate path
        soh = (capacityRatio * 0.60f)
            + (cycleFactor   * 0.25f)
            + (tempFactor    * 0.15f);
    } else {
        // No measurement yet — use cycle + temp model only
        soh = (cycleFactor * 0.65f)
            + (tempFactor  * 0.35f);
    }

    return constrain(soh * 100.0f, 0.0f, 100.0f);
}
```

### Example Outputs

| Scenario | Capacity Ratio | Cycle Factor | Temp Factor | **SoH** |
|---|---|---|---|---|
| New battery, 0 cycles | 1.00 | 1.00 | 1.00 | **100%** |
| 200 cycles, some heat | 0.94 | 0.94 | 0.97 | **~94%** |
| 500 cycles, hot use | 0.85 | 0.84 | 0.90 | **~85%** |
| 800 cycles, heavy stress | 0.72 | 0.69 | 0.85 | **~73%** |

---

## 4. BLE Payload to App

Add a dedicated GATT characteristic for battery health data. Suggested struct:

```cpp
struct BatteryHealthPacket {
    uint32_t cycleCount;           // Total equivalent full cycles
    float    stateOfHealth;        // 0.0 – 100.0 %
    float    actualCapacityAh;     // Last measured full discharge capacity (Ah)
    float    nominalCapacityAh;    // Original design capacity (Ah)
    float    cumulativeTempStress; // Accumulated temperature stress value
};
```

This packet should be sent alongside (or as an extension of) your existing BMS data characteristic.

---

## 5. Health Thresholds (UI)

Use these thresholds in the NexusBMS / NexusOwie app to display battery condition to the user:

| SoH Range | Label | Suggested Color |
|---|---|---|
| 100% – 85% | Good | 🟢 Green |
| 84% – 75% | Normal Degradation | 🟡 Yellow |
| 74% – 65% | Service Recommended | 🟠 Orange |
| Below 65% | Replace Battery | 🔴 Red |

> Apple's threshold for "Service Recommended" is **80%** for iPhones. You can tune this cutoff per your product spec or customer expectations.

---

## 6. NVS Write Strategy

To protect NVS flash endurance (~10,000 writes per key), follow this write schedule:

| Data | Write Trigger |
|---|---|
| `cycleCount` | Only when cycle count increments |
| `cumulativeDischargeAh` | On cycle increment, or every 60s |
| `actualCapacityAh` | At end of each full measured discharge |
| `cumulativeTempStress` | Every 60s if above 40°C |

Use a single `Preferences` namespace (e.g., `"battery"`) to group all keys and minimize overhead.

---

## Open Items / Future Tuning

- [ ] Confirm nominal pack capacity (Ah) to calibrate cycle aging constants
- [ ] Obtain cell datasheet cycle-life curve to validate piecewise degradation model
- [ ] Decide SoH "Service Recommended" threshold for NexusBMS product spec
- [ ] Integrate `BatteryHealthPacket` into NexusOwie GATT characteristic map
- [ ] Add SoH history logging (store last N readings with timestamps) for trend display in app
