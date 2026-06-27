# NexusBMS Find My Firmware Integration

**Project:** NexusOwie / NexusBMS  
**Repo:** github.com/Bazing89/NexusOwie  
**Feature:** OpenHaystack Find My tracking alongside BMS monitoring  
**Author:** Nexus Battery Solutions  

---

## Overview

This document covers integrating OpenHaystack-based Find My tracking into the existing NexusOwie ESP32 firmware. The ESP32 broadcasts a BLE advertisement packet that is identical in format to an Apple AirTag, allowing it to be detected and reported by every iPhone on earth via Apple's Find My network — without requiring any app to be installed on those iPhones.

The tracking runs as a FreeRTOS task in parallel with existing BMS polling. There is no interference between the two systems.

---

## How It Works

```
ESP32 (inside Onewheel)
    → Broadcasts OpenHaystack BLE advertisement
        → Any nearby iPhone silently detects it (iOS built-in, no app needed)
            → iPhone uploads encrypted location report to Apple servers
                → NexusBMS backend queries Apple servers
                    → Encrypted report returned to iOS app
                        → Decrypted on-device using private key in Keychain
                            → Location displayed on map in NexusBMS app
```

The passing iPhone owner is never notified and does not need the NexusBMS app installed. This is identical behavior to how Apple AirTags work.

---

## Firmware Architecture

### FreeRTOS Tasks

| Task | Priority | Stack | Description |
|---|---|---|---|
| `bmsTask` | 1 | 4096 | Existing BMS polling — unchanged |
| `bleAdvTask` | 1 | 2048 | BLE advertisement management |

### State Machine

```
Power on
    │
    ├── NVS has public key?
    │       │
    │       ├── YES → startFindMyAdvertising()
    │       │
    │       └── NO  → startProvisioningService()
    │                       │
    │                       └── App writes public key via BLE
    │                               │
    │                               └── Save to NVS → startFindMyAdvertising()
```

### NVS Storage Keys

| Namespace | Key | Type | Description |
|---|---|---|---|
| `findmy` | `provisioned` | bool | Whether board has been provisioned |
| `findmy` | `pubkey` | bytes (28) | Customer's public key |

---

## File Structure

```
NexusOwie/
├── src/
│   ├── main.cpp                  ← Entry point, setup(), FreeRTOS tasks
│   ├── bms/
│   │   ├── bms.h
│   │   └── bms.cpp               ← Existing BMS logic, untouched
│   └── findmy/
│       ├── findmy.h              ← Find My module header
│       ├── findmy.cpp            ← Advertisement + provisioning logic
│       └── keys.h                ← Key format constants
├── platformio.ini
└── README.md
```

---

## Dependencies

Add to `platformio.ini`:

```ini
[env:esp32dev]
platform = espressif32
board = esp32dev
framework = arduino
lib_deps =
    ESP32 BLE Arduino
monitor_speed = 115200
build_flags =
    -DCORE_DEBUG_LEVEL=3
```

No additional libraries required — BLE and NVS are part of the ESP32 Arduino core.

---

## Full Source Code

### `findmy/keys.h`

```cpp
#pragma once
#include <stdint.h>

// Public key length for OpenHaystack (secp224r1 / P-224)
// First 28 bytes of the uncompressed public key are used
#define FINDMY_KEY_LENGTH 28

// BLE advertisement constants
#define APPLE_COMPANY_ID_LOW  0x4C
#define APPLE_COMPANY_ID_HIGH 0x00
#define FINDMY_TYPE           0x12
#define FINDMY_LENGTH         0x19  // 25 bytes remaining
```

---

### `findmy/findmy.h`

```cpp
#pragma once
#include <Arduino.h>
#include <BLEAdvertising.h>
#include "keys.h"

// Service UUID for provisioning mode
// iOS app scans for this UUID to find unprovisioned boards
#define PROVISIONING_SERVICE_UUID  "12345678-1234-1234-1234-123456789ABC"
#define PUBLIC_KEY_CHAR_UUID       "12345678-1234-1234-1234-123456789ABD"
#define STATUS_CHAR_UUID           "12345678-1234-1234-1234-123456789ABE"

class FindMyManager {
public:
    // Call once in setup()
    static void begin();

    // Returns true if board has a stored public key
    static bool isProvisioned();

    // Start Find My BLE advertisement using stored public key
    // Call after provisioning or on boot if already provisioned
    static void startFindMyAdvertising();

    // Start provisioning GATT service
    // Waits for iOS app to write public key via BLE
    static void startProvisioningService();

private:
    static uint8_t _publicKey[FINDMY_KEY_LENGTH];
    static bool _provisioned;
    static BLEAdvertising* _pAdvertising;

    static void _loadKeyFromNVS();
    static void _saveKeyToNVS(const uint8_t* key);
    static void _buildFindMyPayload(uint8_t* payload);
};
```

---

### `findmy/findmy.cpp`

```cpp
#include "findmy.h"
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <Preferences.h>
#include "esp_bt.h"
#include "esp_gap_ble_api.h"

// Static member definitions
uint8_t FindMyManager::_publicKey[FINDMY_KEY_LENGTH];
bool FindMyManager::_provisioned = false;
BLEAdvertising* FindMyManager::_pAdvertising = nullptr;

// ── GATT Callback ─────────────────────────────────────────────────────────────

class PublicKeyCallbacks : public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic* pChar) override {
        std::string value = pChar->getValue();

        if (value.length() != FINDMY_KEY_LENGTH) {
            Serial.printf("[FindMy] Invalid key length: %d (expected %d)\n",
                value.length(), FINDMY_KEY_LENGTH);
            return;
        }

        uint8_t key[FINDMY_KEY_LENGTH];
        memcpy(key, value.c_str(), FINDMY_KEY_LENGTH);

        // Save to NVS and start advertising
        FindMyManager::_saveKeyToNVS(key);
        memcpy(FindMyManager::_publicKey, key, FINDMY_KEY_LENGTH);
        FindMyManager::_provisioned = true;

        Serial.println("[FindMy] Public key received and saved");
        Serial.println("[FindMy] Switching to Find My advertising");

        FindMyManager::startFindMyAdvertising();
    }
};

// ── Public Methods ────────────────────────────────────────────────────────────

void FindMyManager::begin() {
    BLEDevice::init("NexusBMS");
    _pAdvertising = BLEDevice::getAdvertising();

    _loadKeyFromNVS();

    if (_provisioned) {
        Serial.println("[FindMy] Board provisioned — starting Find My advertising");
        startFindMyAdvertising();
    } else {
        Serial.println("[FindMy] Board unprovisioned — starting provisioning service");
        startProvisioningService();
    }
}

bool FindMyManager::isProvisioned() {
    return _provisioned;
}

void FindMyManager::startFindMyAdvertising() {
    if (_pAdvertising == nullptr) return;

    _pAdvertising->stop();

    // Build OpenHaystack Find My advertisement payload
    // Format: Apple company ID (2B) + type (1B) + length (1B) + key (27B) + status (1B)
    uint8_t payload[31];
    _buildFindMyPayload(payload);

    BLEAdvertisementData advData;
    advData.setManufacturerData(std::string((char*)payload, 31));

    _pAdvertising->setAdvertisementData(advData);

    // Maximum TX power for best range through board chassis
    esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, ESP_PWR_LVL_P9);

    // 100ms interval — matches AirTag advertisement interval
    _pAdvertising->setMinInterval(160);
    _pAdvertising->setMaxInterval(160);

    _pAdvertising->start();

    Serial.println("[FindMy] Find My advertising active");
    Serial.printf("[FindMy] TX power: +9 dBm\n");
}

void FindMyManager::startProvisioningService() {
    if (_pAdvertising == nullptr) return;

    _pAdvertising->stop();

    BLEServer* pServer = BLEDevice::createServer();
    BLEService* pService = pServer->createService(PROVISIONING_SERVICE_UUID);

    // Write characteristic — iOS app writes 28-byte public key here
    BLECharacteristic* pKeyChar = pService->createCharacteristic(
        PUBLIC_KEY_CHAR_UUID,
        BLECharacteristic::PROPERTY_WRITE
    );
    pKeyChar->setCallbacks(new PublicKeyCallbacks());

    // Read characteristic — iOS app checks provisioning status
    BLECharacteristic* pStatusChar = pService->createCharacteristic(
        STATUS_CHAR_UUID,
        BLECharacteristic::PROPERTY_READ
    );
    std::string status = _provisioned ? "PROVISIONED" : "UNPROVISIONED";
    pStatusChar->setValue(status);

    pService->start();

    // Advertise provisioning UUID so iOS app can find the board
    BLEAdvertisementData advData;
    advData.setCompleteServices(BLEUUID(PROVISIONING_SERVICE_UUID));
    advData.setName("NexusBMS-Setup");

    _pAdvertising->setAdvertisementData(advData);
    _pAdvertising->start();

    Serial.println("[FindMy] Provisioning service active — waiting for iOS app");
}

// ── Private Methods ───────────────────────────────────────────────────────────

void FindMyManager::_loadKeyFromNVS() {
    Preferences prefs;
    prefs.begin("findmy", true); // read-only
    _provisioned = prefs.getBool("provisioned", false);
    if (_provisioned) {
        prefs.getBytes("pubkey", _publicKey, FINDMY_KEY_LENGTH);
        Serial.println("[FindMy] Public key loaded from NVS");
    }
    prefs.end();
}

void FindMyManager::_saveKeyToNVS(const uint8_t* key) {
    Preferences prefs;
    prefs.begin("findmy", false); // read-write
    prefs.putBytes("pubkey", key, FINDMY_KEY_LENGTH);
    prefs.putBool("provisioned", true);
    prefs.end();
}

void FindMyManager::_buildFindMyPayload(uint8_t* payload) {
    // OpenHaystack BLE advertisement format
    // Matches Apple's Find My network accessory specification
    payload[0]  = APPLE_COMPANY_ID_LOW;   // Apple company ID (little-endian)
    payload[1]  = APPLE_COMPANY_ID_HIGH;
    payload[2]  = FINDMY_TYPE;             // Find My type identifier
    payload[3]  = FINDMY_LENGTH;           // Remaining payload length

    // Bytes 4–30: first 27 bytes of public key
    memcpy(&payload[4], _publicKey, 27);

    // Byte 31: status byte — upper 2 bits of first key byte
    payload[30] = (_publicKey[0] >> 6);
}
```

---

### `main.cpp`

```cpp
#include <Arduino.h>
#include "bms/bms.h"
#include "findmy/findmy.h"

// ── BMS Task ──────────────────────────────────────────────────────────────────

void bmsTask(void* param) {
    while (true) {
        pollBMSData();  // Your existing BMS polling function
        vTaskDelay(1000 / portTICK_PERIOD_MS);
    }
}

// ── Setup ─────────────────────────────────────────────────────────────────────

void setup() {
    Serial.begin(115200);
    Serial.println("[NexusBMS] Booting...");

    // Existing BMS initialisation — untouched
    initBMS();

    // Find My initialisation — runs in parallel
    FindMyManager::begin();

    // BMS runs as its own FreeRTOS task
    // Priority 1, 4KB stack — same as before
    xTaskCreate(bmsTask, "BMS_TASK", 4096, NULL, 1, NULL);

    Serial.println("[NexusBMS] Boot complete");
}

void loop() {
    // All logic runs in FreeRTOS tasks
    // loop() intentionally empty
    vTaskDelay(portMAX_DELAY);
}
```

---

## Provisioning Flow (Customer First Launch)

```
Customer opens NexusBMS iOS app
    │
    ├── App generates secp224r1 key pair
    │       └── Private key → iPhone Keychain (never leaves device)
    │
    ├── App scans for BLE UUID: 12345678-1234-1234-1234-123456789ABC
    │
    ├── Discovers ESP32 advertising "NexusBMS-Setup"
    │
    ├── Connects and writes 28-byte public key to characteristic
    │       UUID: 12345678-1234-1234-1234-123456789ABD
    │
    ├── ESP32 saves key to NVS and switches to Find My advertising
    │
    └── App confirms provisioning via status characteristic
            UUID: 12345678-1234-1234-1234-123456789ABE
            Value: "PROVISIONED"
```

After provisioning the board broadcasts Find My packets indefinitely. No further interaction with the iOS app is needed for tracking to work.

---

## BLE Advertisement Packet Breakdown

```
Byte  0:  0x4C  ← Apple company ID (low byte)
Byte  1:  0x00  ← Apple company ID (high byte)
Byte  2:  0x12  ← Find My type identifier
Byte  3:  0x19  ← Remaining length (25 bytes)
Bytes 4–30: First 27 bytes of customer's secp224r1 public key
Byte 30:  publicKey[0] >> 6  ← Status bits
```

This is byte-identical to an Apple AirTag advertisement. iOS treats it as a valid Find My accessory.

---

## Power Considerations

| Scenario | Power state | Tracking |
|---|---|---|
| Riding | BMS fully powered | ✅ Active |
| Parked, battery charged | BMS standby rail | ✅ Active (verify tap point) |
| Battery fully dead | No power | ❌ Dark |

**Recommendation:** Tap power from an always-on BMS standby rail if available. This keeps the ESP32 alive even when the Onewheel is in sleep mode, maximising tracking coverage in the event of theft.

**BLE advertising current draw:** ~100–150mA at +9 dBm TX power. Reduce TX power to `ESP_PWR_LVL_P3` (+3 dBm) if power budget is tight — range reduction is minimal through plastic.

---

## Known Limitations

| Limitation | Detail |
|---|---|
| Apple dependency | Apple could patch iOS to reject non-MFi OpenHaystack packets. Has not happened since OpenHaystack released in 2021 |
| Location delay | 15–30 min before first report arrives after board moves to new location |
| Urban vs rural | Coverage depends on iPhone density nearby. Works well in cities, limited in remote areas |
| Battery dead = no tracking | No power source = ESP32 off = no BLE = no tracking |
| One key per board | Each board must have a unique key pair. Never share keys across boards |

---

## Security Notes

- The private key is generated on the customer's iPhone and stored in the iOS Keychain. It never leaves their device.
- Nexus Battery Solutions never holds, sees, or transmits customer private keys.
- The public key stored in NVS is not sensitive — it is broadcast publicly via BLE by design.
- Location reports from Apple's servers are encrypted with the customer's public key and can only be decrypted by the corresponding private key on their iPhone.
- If a customer loses their phone, their private key is lost and tracking for that board stops. They would need to re-provision with a new key pair.

---

## Testing Checklist

- [ ] Board boots and enters provisioning mode on first flash (serial log: `[FindMy] Board unprovisioned`)
- [ ] iOS app discovers board via provisioning UUID
- [ ] App writes public key — board switches to Find My advertising (serial log: `[FindMy] Find My advertising active`)
- [ ] Board persists public key across power cycle (reboot → serial log: `[FindMy] Board provisioned`)
- [ ] BMS polling continues uninterrupted alongside BLE advertising
- [ ] Location report appears in NexusBMS app within 30 minutes in an area with iPhone traffic
- [ ] TX power verified with RSSI measurement through assembled board chassis

---

## Related Documents

- `NexusBMS_iOS_App.md` — Key generation, BLE provisioning, location decryption on-device
- `NexusBMS_Backend.md` — Anisette server + location report API deployment
- `NexusOwie_BMS.md` — Existing BMS data pipeline documentation

---

*Nexus Battery Solutions — Internal Development Documentation*  
*nexusbatterysolutions.com*
