// OpenWrt Remote
// ESP32-C3 Super Mini wired to the serial console of a VSOL V2802RH running OpenWrt.
// Gives a web dashboard (PON, LAN1/LAN2), a web terminal, and LuCI tunnelled over the UART.

#include <Arduino.h>
#include <ArduinoOTA.h>
#include <LittleFS.h>
#include "console.h"
#include "hw.h"
#include "proxy.h"
#include "settings.h"
#include "web.h"
#include "wifi_mgr.h"

// Hold the BOOT button for 8 s while running -> factory reset.
// (Holding it during reset would enter the ROM download mode instead.)
#define BOOT_BUTTON 9

static void checkResetButton() {
  static uint32_t pressedAt = 0;
  if (digitalRead(BOOT_BUTTON) == LOW) {
    if (!pressedAt) pressedAt = millis();
    if (millis() - pressedAt > 8000) {
      Serial.println("[sys] factory reset");
      factoryReset();
      delay(100);
      ESP.restart();
    }
  } else {
    pressedAt = 0;
  }
}

// OTA from PlatformIO over Wi-Fi: pio run -e ota -t upload
// Only the app slot is rewritten: Wi-Fi, passwords and all settings (NVS) are kept.
static void otaLoop() {
  static bool started = false;
  if (!started && WifiMgr::staConnected()) {
    ArduinoOTA.setHostname(cfg.hostname.c_str());
    ArduinoOTA.setMdnsEnabled(false);  // WifiMgr already runs mDNS
    if (cfg.adminPass.length()) ArduinoOTA.setPassword(cfg.adminPass.c_str());
    ArduinoOTA.onStart([]() { Serial.println("[ota] start"); });
    ArduinoOTA.onEnd([]() { Serial.println("[ota] done, rebooting"); });
    ArduinoOTA.onError([](ota_error_t e) { Serial.printf("[ota] error %u\n", e); });
    ArduinoOTA.begin();
    started = true;
    Serial.println("[ota] ArduinoOTA ready on port 3232");
  }
  if (started) ArduinoOTA.handle();
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n[sys] OpenWrt Remote starting");
  pinMode(BOOT_BUTTON, INPUT_PULLUP);

  loadSettings();
  Hw::begin();
  if (!LittleFS.begin(true)) Serial.println("[fs] LittleFS mount failed");

  WifiMgr::begin();
  Console::begin();
  Web::begin();
  Serial.printf("[sys] ready, console on RX=GPIO%d TX=GPIO%d @ %lu baud\n", cfg.rxPin, cfg.txPin,
                (unsigned long)cfg.baud);
}

void loop() {
  WifiMgr::loop();
  Console::loopTick();
  Web::loop();
  otaLoop();
  checkResetButton();
  Hw::loop();
  Proxy::loop();
  delay(2);
}
