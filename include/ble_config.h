// BLE GATT transport for the iOS app (ESP32 + NimBLE).
//
// GATT
//   Service UUID:  see kOwieBleServiceUuid
//   One characteristic (NOTIFY / READ):  kOwieBleDataCharUuid
//     Subscripe to notifications; chunks use the frame layout below.
//
// Binary chunk layout (20 bytes per notification, BLE 4.0 safe):
//   byte 0:  stream type — 0 = raw BMS frame (same bytes as old WebSocket
//            /rawdata), 1 = UTF-8 JSON status (like GET /autoupdate),
//            2 = binary BatteryHealthPacket (see battery_health_monitor.h).
//   byte 1-2: msg_id, uint16_t little-endian (new id for each logical message).
//   byte 3:  frag_idx  (0 .. frag_count-1)
//   byte 4:  frag_count (>= 1; max 255 fragments, 15 data bytes per fragment)
//   byte 5-19: payload slice (up to 15 bytes)
//
// Reassembly: concatenate payload slices in increasing frag_idx order until
// you have a full message of implicit length (sum of slice lengths) for
// that msg_id. JSON is always UTF-8; raw BMS is binary.
//
// Stream type byte: 0 = raw BMS, 1 = JSON status (use OWIE_BLE_STREAM_* below).

#ifndef BLE_CONFIG_H
#define BLE_CONFIG_H

// 128-bit UUIDs (string form for NimBLE and CoreBluetooth on iOS)
#define OWIE_BLE_SERVICE_UUID "2f7e9c5a-0b3a-4d1e-8c2a-1a2b3c4d5e6f"
#define OWIE_BLE_DATA_CHAR_UUID "2f7e9c5b-0b3a-4d1e-8c2a-1a2b3c4d5e6f"

#define OWIE_BLE_STREAM_RAW_BMS 0U
#define OWIE_BLE_STREAM_STATUS_JSON 1U
#define OWIE_BLE_STREAM_BATTERY_HEALTH 2U

#endif  // BLE_CONFIG_H
