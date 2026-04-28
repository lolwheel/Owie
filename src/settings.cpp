#include "settings.h"

#include <algorithm>

#include <Esp.h>
#include <Preferences.h>

#include "dprint.h"
#include "pb_decode.h"
#include "pb_encode.h"
#include "task_queue.h"

namespace {
SettingsMsg __settings = SettingsMsg_init_default;

SettingsMsg DEFAULT_SETTINGS = SettingsMsg_init_default;

const char kPrefKey[] = "st";
uint8_t settingsBuffer[2 + 2048];
Preferences prefs;
bool prefsOpen = false;

void ensurePrefs() {
  if (prefsOpen) {
    return;
  }
  prefs.begin("nexusowie", false);
  prefsOpen = true;
}
}  // namespace

SettingsMsg* const Settings = &__settings;

void sanitizeWifiPowerSetting() {
  if (Settings->wifi_power < 8 || Settings->wifi_power > 17) {
    Settings->wifi_power = 9;
  }
}

void loadSettings() {
  ensurePrefs();
  const size_t total = prefs.getBytesLength(kPrefKey);
  if (total < 2) {
    nukeSettings();
    return;
  }
  if (total > sizeof(settingsBuffer)) {
    nukeSettings();
    return;
  }
  prefs.getBytes(kPrefKey, settingsBuffer, total);
  const uint16_t len = *reinterpret_cast<uint16_t*>(settingsBuffer);
  const size_t cap = std::min(static_cast<size_t>(len), sizeof(settingsBuffer) - 2);
  auto istream = pb_istream_from_buffer(settingsBuffer + 2, cap);
  if (pb_decode(&istream, &SettingsMsg_msg, Settings)) {
    DPRINTF("Read and decoded settings, size = %d bytes.", (int)len);
    sanitizeWifiPowerSetting();
    return;
  }
  DPRINTLN("Failed to decode settings, resetting.");
  nukeSettings();
}

int32_t saveSettings() {
  ensurePrefs();
  auto stream =
      pb_ostream_from_buffer(settingsBuffer + 2, sizeof(settingsBuffer) - 2);
  if (!pb_encode(&stream, &SettingsMsg_msg, Settings)) {
    DPRINTLN("Failed to encode settings.");
    return -1;
  }
  *reinterpret_cast<uint16_t*>(settingsBuffer) =
      static_cast<uint16_t>(stream.bytes_written);
  const size_t outLen = 2 + stream.bytes_written;
  if (!prefs.putBytes(kPrefKey, settingsBuffer, outLen)) {
    return -1;
  }
  DPRINTF("Serialized settings, size = %d bytes.", stream.bytes_written);
  return static_cast<int32_t>(stream.bytes_written);
}

int32_t saveSettingsAndRestartSoon() {
  int32_t code = saveSettings();
  TaskQueue.postOneShotTask([]() { ESP.restart(); }, 1000L);
  return code;
}

void disableFlashPageRotation() {}

void nukeSettings() {
  *Settings = DEFAULT_SETTINGS;
  sanitizeWifiPowerSetting();
  saveSettings();
}
