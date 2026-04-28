// BLE GATT server (ESP32 + NimBLE). See include/ble_config.h for wire format.

#include "ble_config.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <string.h>

#include "ArduinoJson.h"
#include "bms_relay.h"
#include "task_queue.h"

BmsRelay* g_relay = nullptr;
NimBLEServer* g_server = nullptr;
NimBLECharacteristic* g_dataChar = nullptr;

// 5-byte header + 15 bytes payload = 20 (fits default BLE ATT MTU 23-3=20)
constexpr size_t kMaxPayloadPerChunk = 15;
constexpr size_t kChunkTotal = 5 + kMaxPayloadPerChunk;

uint16_t g_next_msg_id = 0;

static String uptimeString() {
  const unsigned long nowSecs = millis() / 1000;
  const int hrs = nowSecs / 3600;
  const int mins = (nowSecs % 3600) / 60;
  const int secs = nowSecs % 60;
  String ret;
  if (hrs) {
    ret.concat(hrs);
    ret.concat('h');
  }
  ret.concat(mins);
  ret.concat('m');
  ret.concat(secs);
  ret.concat('s');
  return ret;
}

static String generateOwieStatusJson() {
  if (!g_relay) {
    return "{}";
  }
  DynamicJsonDocument status(1024);
  String jsonOutput;
  const uint16_t* cellMillivolts = g_relay->getCellMillivolts();
  String out;
  out.reserve(256);
  for (int i = 0; i < 3; i++) {
    out.concat("<tr>");
    for (int j = 0; j < 5; j++) {
      out.concat("<td>");
      out.concat(cellMillivolts[i * 5 + j] / 1000.0);
      out.concat("</td>");
    }
    out.concat("<tr>");
  }

  status["TOTAL_VOLTAGE"] =
      String(g_relay->getTotalVoltageMillivolts() / 1000.0, 2) + "v";
  status["CURRENT_AMPS"] =
      String(g_relay->getCurrentMilliamps() / 1000.0, 1) + " Amps";
  status["BMS_SOC"] = String(g_relay->getBmsReportedSOC()) + "%";
  status["OVERRIDDEN_SOC"] = String(g_relay->getOverriddenSOC()) + "%";
  status["USED_CHARGE_MAH"] = String(g_relay->getUsedChargeMah()) + " mAh";
  status["REGENERATED_CHARGE_MAH"] =
      String(g_relay->getRegeneratedChargeMah()) + " mAh";
  status["UPTIME"] = uptimeString();
  status["CELL_VOLTAGE_TABLE"] = out;
  const int8_t* th = g_relay->getTemperaturesCelsius();
  String tempRow = "<tr>";
  for (int i = 0; i < 5; i++) {
    tempRow.concat("<td>");
    tempRow.concat(th[i]);
    tempRow.concat("</td>");
  }
  tempRow.concat("<tr>");
  status["TEMPERATURE_TABLE"] = tempRow;

  serializeJson(status, jsonOutput);
  return jsonOutput;
}

static void sendChunked(uint8_t type, const uint8_t* data, size_t len) {
  if (g_dataChar == nullptr) {
    return;
  }
  if (g_server == nullptr || g_server->getConnectedCount() == 0) {
    return;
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
  if (g_relay == nullptr) {
    return;
  }
  String j = generateOwieStatusJson();
  sendChunked(OWIE_BLE_STREAM_STATUS_JSON,
              reinterpret_cast<const uint8_t*>(j.c_str()), j.length());
}

static void scheduleStatusPush() {
  pushStatusTask();
  TaskQueue.postOneShotTask(scheduleStatusPush, 1000L);
}

class ServerCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* s) override { (void)s; }

  void onDisconnect(NimBLEServer* s) override {
    (void)s;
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
  adv->setMinInterval(32);
  adv->setMaxInterval(160);
  NimBLEDevice::startAdvertising();
}

void setupBleTransport(BmsRelay* relay) {
  g_relay = relay;
  initBleNameAndAdvertising();
  // 1 Hz status JSON, same idea as GET /autoupdate polling.
  TaskQueue.postOneShotTask(scheduleStatusPush, 1000L);
}

void streamBMSPacket(uint8_t* const data, size_t len) {
  sendChunked(OWIE_BLE_STREAM_RAW_BMS, data, len);
}
