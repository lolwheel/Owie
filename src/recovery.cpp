#include "recovery.h"

#include <DNSServer.h>
#include <WiFi.h>

#include <ESPAsyncWebServer.h>

#include "async_ota.h"
#include "data.h"
#include "settings.h"
#include "task_queue.h"

#define SSID_NAME ("Owie-recovery")

namespace {
DNSServer dnsServer;
AsyncWebServer webServer(80);
}  // namespace

void recovery_setup() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(SSID_NAME);
  WiFi.setTxPower(WIFI_POWER_2dBm);

  dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
  dnsServer.start(53, "*", WiFi.softAPIP());

  nukeSettings();

  webServer.onNotFound([&](AsyncWebServerRequest* request) {
    request->redirect("http://" + WiFi.softAPIP().toString() + "/update");
  });
  webServer.on("/styles.css", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncWebServerResponse* response = request->beginResponse_P(
        200, "text/css", STYLES_CSS_PROGMEM_ARRAY, STYLES_CSS_SIZE);
    response->addHeader("Cache-Control", "max-age=3600");
    request->send(response);
  });
  AsyncOta.listen(&webServer);
  webServer.begin();
  TaskQueue.postRecurringTask(
      []() { dnsServer.processNextRequest(); });
}
