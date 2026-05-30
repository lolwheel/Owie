// Test-only WiFi soft AP + status page. BLE stays the primary transport.
// Connect to the AP and open http://192.168.4.1/ to verify live BMS data.

#include "wifi_test_ap.h"

#include <Arduino.h>
#include <WiFi.h>

#include <ESPAsyncWebServer.h>

#include "data.h"
#include "status_json.h"

namespace {
AsyncWebServer webServer(80);
BmsRelay* s_relay = nullptr;
}  // namespace

void setupTestWifiAp(BmsRelay* relay) {
  s_relay = relay;

  char ssid[32];
  const uint64_t mac = ESP.getEfuseMac();
  const uint16_t id = static_cast<uint16_t>(mac & 0xffff);
  snprintf(ssid, sizeof(ssid), "NexusOwie-test-%04X", id);

  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  WiFi.setSleep(false);
  WiFi.softAP(ssid);

  webServer.on("/", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncWebServerResponse* response = request->beginResponse_P(
        200, "text/html", INDEX_HTML_PROGMEM_ARRAY, INDEX_HTML_SIZE);
    request->send(response);
  });
  webServer.on("/autoupdate", HTTP_GET, [](AsyncWebServerRequest* request) {
    request->send(200, "application/json", buildOwieStatusJson(s_relay));
  });
  webServer.on("/styles.css", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncWebServerResponse* response = request->beginResponse_P(
        200, "text/css", STYLES_CSS_PROGMEM_ARRAY, STYLES_CSS_SIZE);
    response->addHeader("Cache-Control", "max-age=3600");
    request->send(response);
  });
  webServer.begin();

  Serial.printf("Test WiFi AP: %s (open) -> http://%s/\n", ssid,
                WiFi.softAPIP().toString().c_str());
}
