#include "status_json.h"

#include <Arduino.h>

#include "ArduinoJson.h"
#include "battery_health_monitor.h"
#include "bms_relay.h"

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

String buildOwieStatusJson(BmsRelay* relay) {
  DynamicJsonDocument status(1024);
  String jsonOutput;
  status["UPTIME"] = uptimeString();

  if (!relay) {
    serializeJson(status, jsonOutput);
    return jsonOutput;
  }

  const uint16_t* cellMillivolts = relay->getCellMillivolts();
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
      String(relay->getTotalVoltageMillivolts() / 1000.0, 2) + "v";
  status["CURRENT_AMPS"] =
      String(relay->getCurrentMilliamps() / 1000.0, 1) + " Amps";
  status["BMS_SOC"] = String(relay->getBmsReportedSOC()) + "%";
  status["OVERRIDDEN_SOC"] = String(relay->getOverriddenSOC()) + "%";
  status["USED_CHARGE_MAH"] = String(relay->getUsedChargeMah()) + " mAh";
  status["REGENERATED_CHARGE_MAH"] =
      String(relay->getRegeneratedChargeMah()) + " mAh";
  status["CELL_VOLTAGE_TABLE"] = out;
  const int8_t* th = relay->getTemperaturesCelsius();
  String tempRow = "<tr>";
  for (int i = 0; i < 5; i++) {
    tempRow.concat("<td>");
    tempRow.concat(th[i]);
    tempRow.concat("</td>");
  }
  tempRow.concat("<tr>");
  status["TEMPERATURE_TABLE"] = tempRow;

  const BatteryHealthMonitor& health = relay->getBatteryHealthMonitor();
  const float soh = health.getStateOfHealth();
  status["CYCLE_COUNT"] = String(health.getCycleCount());
  status["STATE_OF_HEALTH"] = String(soh, 1) + "%";
  status["ACTUAL_CAPACITY_AH"] = String(health.getActualCapacityAh(), 2) + " Ah";
  status["NOMINAL_CAPACITY_AH"] =
      String(health.getNominalCapacityAh(), 2) + " Ah";
  status["BATTERY_HEALTH_LABEL"] = BatteryHealthMonitor::healthLabelForSoh(soh);

  serializeJson(status, jsonOutput);
  return jsonOutput;
}
