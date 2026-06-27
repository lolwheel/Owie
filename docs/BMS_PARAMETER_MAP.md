# BMS Parameter Map

How NexusOwie obtains each battery value from the BMS UART stream (`115200 8N1`, RS485 BMS → main board).

All frames share this layout:

```
[ FF 55 AA ] [ type ] [ body … ] [ CRC hi ] [ CRC lo ]
  preamble     1 B      variable      2 B (BE sum of all prior bytes)
```

Body starts at **frame offset 4**. Multi-byte integers in the body are **big-endian** unless noted. Parsers live in `lib/bms/packet_parsers.cpp`.

For BLE transport and JSON field names, see [`BLE_TRANSPORT.md`](BLE_TRANSPORT.md).

---

## Frame envelope

| param | len | data | desc |
|-------|-----|------|------|
| `preamble` | 3 | `FF 55 AA` | Fixed sync bytes; `BmsRelay` discards bytes until this matches |
| `type` | 1 | `frame[3]` | Message type (0x0–0x11); selects body length from `PACKET_LENGTHS_BY_TYPE` |
| `body` | varies | `frame[4 .. len-3]` | Payload; length = total frame len − 6 (3 preamble + 1 type + 2 CRC) |
| `crc` | 2 | `frame[len-2 .. len-1]` | Big-endian; sum of all bytes before CRC must equal CRC value |

---

## Type 0x0 — Status (`bmsStatusParser`)

| param | len | data | desc |
|-------|-----|------|------|
| `status_flags` | 1 | `int8` @ body[0] | Raw status byte → `last_status_byte_` |
| `is_charging` | — | `body[0] & 0x20` | Bit 5 set while charging |
| `is_battery_empty` | — | `body[0] & 0x04` | Bit 2 set when BMS reports empty |
| `is_battery_temp_out_of_range` | — | `body[0] & 0x03` | Bits 0–1 (hot/cold) |
| `is_battery_overcharged` | — | `body[0] & 0x08` | Bit 3 set when overcharged |
| **Frame total len** | **7** | type = `0x00` | ~1 Hz; also feeds `BatteryFuelGauge::updateChargingStatus()` |

---

## Type 0x2 — Cell voltages (`cellVoltageParser`)

| param | len | data | desc |
|-------|-----|------|------|
| `cell_millivolts[0..14]` | 2 each | `BE int16` @ body[i×2 .. i×2+1] | Per-cell voltage in mV; stored in `cell_millivolts_[15]` |
| `cell_millivolts[15]` | 2 | `BE int16` @ body[30..31] | 16th value on wire; **not used** by firmware |
| `total_voltage_millivolts` | — | `Σ cell_millivolts[0..14]` | Pack total (mV); exposed as JSON `TOTAL_VOLTAGE` |
| `min_cell_millivolts` | — | `min(cell[0..14])` | Lowest cell; fed to fuel gauge for SOC estimate |
| **Frame total len** | **38** | type = `0x02` | ~1 Hz; primary source for cell voltages |

---

## Type 0x3 — State of charge (`batteryPercentageParser`)

| param | len | data | desc |
|-------|-----|------|------|
| `bms_soc_percent` | 1 | `int8` @ body[0] | BMS-reported SOC (0–100%); → `bms_soc_percent_`, JSON `BMS_SOC` |
| `overridden_soc_percent` | — | *(not from BMS)* | From `BatteryFuelGauge::getSoc()`; replaces body[0] when forwarding to MB; JSON `OVERRIDDEN_SOC` only |
| **Frame total len** | **7** | type = `0x03` | Raw BLE stream has **original** BMS byte, not override |

---

## Type 0x4 — Temperatures (`temperatureParser`)

| param | len | data | desc |
|-------|-----|------|------|
| `temperatures_celsius[0..4]` | 1 each | `int8` @ body[i] | Five thermistor readings (°C); → `temperatures_celsius_[5]` |
| `avg_temperature_celsius` | — | `(Σ temps) / 5` | Integer average; used by battery health monitor |
| **Frame total len** | **11** | type = `0x04` | JSON `TEMPERATURE_TABLE` (5 HTML `<td>` cells) |

---

## Type 0x5 — Current (`currentParser`)

| param | len | data | desc |
|-------|-----|------|------|
| `current_milliamps` | 2 | `BE int16` @ body[0..1] × **55** | Signed current in mA (`CURRENT_SCALER`); → JSON `CURRENT_AMPS` |
| **Frame total len** | **8** | type = `0x05` | Also drives fuel gauge + health monitor integration |

---

## Type 0x6 — BMS serial (`bmsSerialParser`)

| param | len | data | desc |
|-------|-----|------|------|
| `captured_serial` | 4 | `BE uint32` @ body[0..3] | Lower 7 digits of BMS sticker number; captured once into `captured_serial_` |
| **Frame total len** | **10** | type = `0x06` | Optional `setBMSSerialOverride()` replaces bytes when forwarding to MB |

---

## Derived values (not direct BMS bytes)

| param | len | data | desc |
|-------|-----|------|------|
| `used_charge_mah` | — | `BatteryFuelGauge`: ∫ discharge current over time | From type **0x5** current + time; JSON `USED_CHARGE_MAH` |
| `regenerated_charge_mah` | — | `BatteryFuelGauge`: ∫ charge current over time | From type **0x5**; JSON `REGENERATED_CHARGE_MAH` |
| `overridden_soc_percent` | — | Fuel gauge: min cell voltage (0x2) + current integration (0x5) + charging flag (0x0) | SOC sent to main board; **not** in raw BLE BMS stream |
| `cycle_count` | — | Health monitor: cumulative discharge Ah / nominal Ah | Inputs: current (0x5), SOC (0x3), temp avg (0x4) |
| `state_of_health` | — | Weighted model (capacity + cycles + temp stress) | Computed; BLE stream type `2` (`BatteryHealthPacket`) |
| `actual_capacity_ah` | — | Full discharge measurement (SOC 95%→10%) | Uses 0x3 + 0x5 |
| `nominal_capacity_ah` | — | Constant (`4.5 Ah` default) | Not from BMS UART |

See [`battery_health_monitoring.md`](battery_health_monitoring.md) for SoH algorithm details.

---

## Known frame lengths by type

From `PACKET_LENGTHS_BY_TYPE` in `lib/bms/packet.h` (`-1` = unused/unknown):

| type | total len | parsed? |
|------|-----------|---------|
| 0x0 | 7 | Yes — status |
| 0x1 | — | No |
| 0x2 | 38 | Yes — cell voltages |
| 0x3 | 7 | Yes — SOC |
| 0x4 | 11 | Yes — temperatures |
| 0x5 | 8 | Yes — current |
| 0x6 | 10 | Yes — serial |
| 0x7 | 13 | No |
| 0x8 | 7 | No |
| 0x9 | 7 | No |
| 0xA | — | No |
| 0xB | 8 | No (power-on, seen once) |
| 0xC–0x11 | 8–16 | No |

---

## Data flow summary

```
BMS UART frame
    │
    ├─ 0x0 → status flags, charging
    ├─ 0x2 → 15 cell mV, total V, fuel-gauge voltage SOC
    ├─ 0x3 → BMS SOC %
    ├─ 0x4 → 5 temps, average °C
    ├─ 0x5 → current (×55 mA)
    └─ 0x6 → BMS serial
         │
         ▼
    BmsRelay state → status JSON (1 Hz) + raw frames (as received)
```

---

## Related source files

| File | Role |
|------|------|
| `lib/bms/packet.h` | Frame lengths by type |
| `lib/bms/packet_parsers.cpp` | Binary decoding of cell/current/SOC/temp/status/serial |
| `lib/bms/bms_relay.h` | State accessors, status bit masks, `CURRENT_SCALER` |
| `lib/bms/battery_fuel_gauge.cc` | SOC override, used/regenerated charge |
| `lib/bms/battery_health_monitor.cc` | Cycle count, SoH, capacity fade |
| `src/status_json.cpp` | JSON field formatting |
| `src/ble_transport.cpp` | BLE streams (raw BMS, JSON, health packet) |
