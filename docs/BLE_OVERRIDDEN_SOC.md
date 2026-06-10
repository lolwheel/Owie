# BLE: Reading Overridden SOC in a Companion App

This document covers a single integration issue: **the app shows BMS SOC but not overridden (fuel-gauge) SOC**.

Overridden SOC is available over BLE, but only on a specific stream and field. Raw BMS packets will never contain it.

For the full BLE protocol (GATT UUIDs, chunk framing, all packet types), see [`BLE_TRANSPORT.md`](BLE_TRANSPORT.md). To show only NexusOwie devices during scan, see [`BLE_SCAN_FILTERING.md`](BLE_SCAN_FILTERING.md).

---

## Problem

Many apps parse **stream 0** (raw BMS frames) and read type `0x3` for battery percentage. That works for **BMS-reported SOC**, but the firmware sends **overridden SOC only in stream 1** (status JSON) as the field `OVERRIDDEN_SOC`.

| Value | Available on stream 0 (raw)? | Available on stream 1 (JSON)? |
|-------|------------------------------|-------------------------------|
| BMS SOC | Yes — type `0x3`, byte at offset 4 | Yes — `"BMS_SOC": "87%"` |
| **Overridden SOC** | **No** | **Yes — `"OVERRIDDEN_SOC": "85%"`** |

Raw stream 0 is emitted **before** the firmware applies the fuel-gauge override (`src/bms_main.cpp` received-packet callback runs before `batteryPercentageParser` in `lib/bms/bms_relay.cpp`).

---

## Fix

1. Reassemble **both** BLE stream types from the data characteristic.
2. On each complete **stream 1** message, parse UTF-8 JSON.
3. Read **`OVERRIDDEN_SOC`** for the SOC shown to the user.
4. Do **not** use raw type `0x3` for overridden SOC.

---

## Prerequisites

Subscribe to notifications on the NexusOwie data characteristic:

| Item | Value |
|------|-------|
| Service UUID | `2f7e9c5a-0b3a-4d1e-8c2a-1a2b3c4d5e6f` |
| Data characteristic UUID | `2f7e9c5b-0b3a-4d1e-8c2a-1a2b3c4d5e6f` |

Each notification is at most 20 bytes and uses this header:

```
byte 0:     stream_type   0 = raw BMS,  1 = status JSON
bytes 1-2:  msg_id        uint16, little-endian
byte 3:     frag_idx
byte 4:     frag_count
bytes 5+:   payload       up to 15 bytes per fragment
```

Reassemble by key **`(stream_type, msg_id)`**. When all fragments `0 .. frag_count-1` are received, concatenate payloads in order.

Status JSON (stream 1) is pushed **once per second** while connected.

---

## JSON payload

Example reassembled stream-1 message:

```json
{
  "UPTIME": "12m34s",
  "TOTAL_VOLTAGE": "63.42v",
  "CURRENT_AMPS": "1.2 Amps",
  "BMS_SOC": "87%",
  "OVERRIDDEN_SOC": "85%",
  "USED_CHARGE_MAH": "1234 mAh",
  "REGENERATED_CHARGE_MAH": "56 mAh",
  "CELL_VOLTAGE_TABLE": "<tr><td>4.22</td>…",
  "TEMPERATURE_TABLE": "<tr><td>25</td>…"
}
```

Important details:

- Field name is exactly **`OVERRIDDEN_SOC`** (all caps, underscore).
- All values are **strings**, including SOC (`"85%"`, not `85`).
- `"BMS_SOC"` and `"OVERRIDDEN_SOC"` are independent; they often differ.

Firmware source: `src/status_json.cpp` → `buildOwieStatusJson()`.

---

## Parsing code

### TypeScript / React Native

```typescript
function parseSocField(value: string | undefined): number | null {
  if (value == null) return null;
  const n = parseInt(value.replace(/%$/, ""), 10);
  if (Number.isNaN(n) || n < 0) return null;
  return n;
}

function onStatusJsonMessage(payload: Uint8Array): void {
  const json = JSON.parse(new TextDecoder().decode(payload));

  const bmsSoc = parseSocField(json.BMS_SOC);           // optional comparison
  const overrideSoc = parseSocField(json.OVERRIDDEN_SOC); // use for UI

  if (overrideSoc != null) {
    setDisplayedSoc(overrideSoc);
  }
}
```

Wire this into your chunk reassembler when `stream_type === 1`.

### Pseudocode

```text
onCompleteMessage(stream_type, payload):
  if stream_type != 1:
    return  // raw 0x3 here is BMS SOC only — not override

  json = UTF8.decode(payload)
  override_soc = parse_soc(json["OVERRIDDEN_SOC"])
  if override_soc != null:
    ui.battery_percent = override_soc

function parse_soc(s):
  if s is missing: return null
  n = integer(s with trailing "%" removed)
  if n < 0: return null
  return n
```

---

## Invalid / not-ready values

| JSON value | Meaning |
|------------|---------|
| `"-1%"` | No type `0x3` BMS packet processed yet |
| `"0%"` | Fuel gauge not calibrated yet (may appear briefly before voltage packets) |
| Valid `"1%"` … `"100%"` | Normal overridden SOC |

Treat `"-1%"` as unavailable, not as 0%. Do not fall back to raw stream `0x3` when override is missing — that shows BMS SOC, not fuel-gauge SOC.

---

## What not to do

| Mistake | Result |
|---------|--------|
| Only reassemble stream 0 | BMS SOC works; override never appears |
| Read type `0x3` from stream 0 for UI SOC | Shows BMS value, not override |
| Wrong JSON key (`override_soc`, `OVERRIDE_SOC`, etc.) | Field not found |
| Expect a number in JSON (`85` instead of `"85%"`) | Parse fails |
| Ignore stream 1 entirely | Override unavailable |

---

## Verification

1. Log every complete stream-1 payload after reassembly.
2. Confirm the string contains `"OVERRIDDEN_SOC":"NN%"` updating about once per second.
3. If present in logs but missing in UI → parsing or field-name bug in the app.
4. If absent from logs → reassembler not handling stream type `1` (or not completing fragments).

Optional cross-check: connect to the device WiFi test AP and compare with `GET /autoupdate` — same JSON as BLE stream 1.

---

## Quick checklist

- [ ] Chunk reassembler handles stream type **1**
- [ ] Reassembly key is `(stream_type, msg_id)`
- [ ] Complete stream-1 payload parsed as UTF-8 JSON
- [ ] UI uses **`OVERRIDDEN_SOC`**, not raw `0x3`
- [ ] Trailing **`%`** stripped before parsing
- [ ] **`"-1%"`** handled as not ready

---

## Related firmware source

| File | Role |
|------|------|
| `src/status_json.cpp` | Builds `BMS_SOC` and `OVERRIDDEN_SOC` JSON fields |
| `src/ble_transport.cpp` | Sends stream 1 at 1 Hz via chunked notifications |
| `lib/bms/packet_parsers.cpp` | Computes override from fuel gauge on type `0x3` |
| `src/bms_main.cpp` | Sends stream 0 before override is applied |
