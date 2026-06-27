// BLE GATT server (ESP32 + NimBLE). See include/ble_config.h for wire format.
//
// Discovery: continuous advertising (~20–100 ms between packets).
// Data (when connected): status JSON and battery health at 1 Hz; raw BMS as UART arrives.

#include "ble_config.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <string.h>

#include "battery_health_monitor.h"
#include "bms_relay.h"
#include "status_json.h"
#include "task_queue.h"

BmsRelay* g_relay = nullptr;
NimBLEServer* g_server = nullptr;
NimBLECharacteristic* g_dataChar = nullptr;

// 5-byte header + 15 bytes payload = 20 (fits default BLE ATT MTU 23-3=20)
constexpr size_t kMaxPayloadPerChunk = 15;
constexpr size_t kChunkTotal = 5 + kMaxPayloadPerChunk;

uint16_t g_next_msg_id = 0;

#if defined(LED_BUILTIN)
// Recurring tasks run every loop(); throttle so the LED blinks visibly while advertising.
static void bleAdvertisingLedTick() {
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  if (adv == nullptr || !adv->isAdvertising()) {
    digitalWrite(LED_BUILTIN, LOW);
    return;
  }
  static unsigned long last_toggle_ms = 0;
  static bool led_on = false;
  const unsigned long now = millis();
  if (now - last_toggle_ms < 400UL) {
    return;
  }
  last_toggle_ms = now;
  led_on = !led_on;
  digitalWrite(LED_BUILTIN, led_on ? HIGH : LOW);
}
#endif

// Split one logical message into 20-byte GATT notifications (see ble_config.h).
// Notifications are sent only while a central is connected; advertising is separate.
static void sendChunked(uint8_t type, const uint8_t* data, size_t len) {
  if (g_dataChar == nullptr) {
    return;
  }
  if (g_server == nullptr || g_server->getConnectedCount() == 0) {
    return;  // no subscriber — skip (advertising still runs in the background)
  }

  if (++g_next_msg_id == 0) {
    g_next_msg_id = 1;
  }
  const uint16_t msg_id = g_next_msg_id;
  if (len == 0) {
    return;
  }
  const size_t frag_count = (len + kMaxPayloadPerChunk - 1) / kMaxPayloadPerChunk;
  if (frag_count > 255) {
    return;  // drop oversized (should not happen for JSON; split raw elsewhere)
  }

  for (size_t f = 0; f < frag_count; f++) {
    const size_t off = f * kMaxPayloadPerChunk;
    const size_t n = (len - off) < kMaxPayloadPerChunk ? (len - off) : kMaxPayloadPerChunk;
    uint8_t buf[kChunkTotal];
    buf[0] = static_cast<uint8_t>(type);
    buf[1] = static_cast<uint8_t>(msg_id & 0xff);
    buf[2] = static_cast<uint8_t>(msg_id >> 8);
    buf[3] = static_cast<uint8_t>(f);
    buf[4] = static_cast<uint8_t>(frag_count);
    memcpy(buf + 5, data + off, n);
    g_dataChar->setValue(buf, 5 + n);
    g_dataChar->notify();
  }
}

static void pushStatusTask() {
  String j = buildOwieStatusJson(g_relay);
  sendChunked(OWIE_BLE_STREAM_STATUS_JSON,
              reinterpret_cast<const uint8_t*>(j.c_str()), j.length());
  if (g_relay != nullptr) {
    const BatteryHealthPacket packet =
        g_relay->getBatteryHealthMonitor().getPacket();
    sendChunked(OWIE_BLE_STREAM_BATTERY_HEALTH,
                reinterpret_cast<const uint8_t*>(&packet), sizeof(packet));
  }
}

// Push status JSON at 1 Hz while connected (re-schedules itself after each push).
static void scheduleStatusPush() {
  pushStatusTask();
  TaskQueue.postOneShotTask(scheduleStatusPush, 1000L);
}

class ServerCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* s) override { (void)s; }

  void onDisconnect(NimBLEServer* s) override {
    (void)s;
    // Resume discovery beacons so the app can reconnect.
    NimBLEDevice::startAdvertising();
  }
};

static void initBleNameAndAdvertising() {
  char name[32];
  uint64_t mac = ESP.getEfuseMac();
  uint16_t id = (uint16_t)(mac & 0xffff);
  snprintf(name, sizeof(name), "NexusOwie-%04X", id);
  NimBLEDevice::init(name);

  g_server = NimBLEDevice::createServer();
  g_server->setCallbacks(new ServerCallbacks());

  NimBLEService* svc = g_server->createService(OWIE_BLE_SERVICE_UUID);
  g_dataChar = svc->createCharacteristic(
      OWIE_BLE_DATA_CHAR_UUID,
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  g_dataChar->setValue("Nexus Owie");
  svc->start();

  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(OWIE_BLE_SERVICE_UUID);
  adv->setName(name);
  // BLE adv interval units are 0.625 ms: 32 ≈ 20 ms, 160 ≈ 100 ms between packets.
  adv->setMinInterval(32);
  adv->setMaxInterval(160);
  NimBLEDevice::startAdvertising();
}

void setupBleTransport(BmsRelay* relay) {
  g_relay = relay;
  initBleNameAndAdvertising();
#if defined(LED_BUILTIN)
  TaskQueue.postRecurringTask(bleAdvertisingLedTick);
#endif
  // 1 Hz status JSON, same idea as GET /autoupdate polling.
  TaskQueue.postOneShotTask(scheduleStatusPush, 1000L);
}

// Called from BmsRelay whenever a BMS UART frame arrives (~1 Hz for voltage, varies by type).
void streamBMSPacket(uint8_t* const data, size_t len) {
  sendChunked(OWIE_BLE_STREAM_RAW_BMS, data, len);
}
