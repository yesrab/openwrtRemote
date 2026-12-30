// OpenWrt Remote
// ESP32-C3 Super Mini or ESP8266 NodeMCU wired to the serial console of a VSOL V2802RH running OpenWrt.
// Gives a web dashboard (PON, LAN1/LAN2), a web terminal, and LuCI tunnelled over the UART.

#include <Arduino.h>
#include <ArduinoOTA.h>
#include "compat.h"
#include "console.h"
#include "hw.h"
#include "oled.h"
#include "proxy.h"
#include "settings.h"
#include "web.h"
#include "wifi_mgr.h"

// A short press shows the next display page. Hold the BOOT button for 8 s while running -> factory reset.
// (Holding it during reset would enter the ROM download mode instead.)

static void checkResetButton() {
  static uint32_t pressedAt = 0;
  if (digitalRead(BOOT_BUTTON) == LOW) {
    if (!pressedAt) pressedAt = millis();
    if (millis() - pressedAt > 8000) {
      Dbg.println("[sys] factory reset");
      factoryReset();
      delay(100);
      ESP.restart();
    }
  } else {
    uint32_t held = pressedAt ? millis() - pressedAt : 0;
    if (held > 30 && held < 1000) Oled::next();
    pressedAt = 0;
  }
}

// OTA from PlatformIO over Wi-Fi: pio run -e ota -t upload
// Only the app slot is rewritten: Wi-Fi, passwords and all settings (NVS) are kept.
static void otaLoop() {
  static bool started = false;
  if (!started && WifiMgr::staConnected()) {
    ArduinoOTA.setHostname(cfg.hostname.c_str());
#ifndef ESP8266
    ArduinoOTA.setMdnsEnabled(false);  // WifiMgr already runs mDNS
#endif
    if (cfg.adminPass.length()) ArduinoOTA.setPassword(cfg.adminPass.c_str());
    ArduinoOTA.onStart([]() { Dbg.println("[ota] start"); });
    ArduinoOTA.onProgress([](unsigned done, unsigned total) {  // loop() stands still meanwhile
      static int last = -1;
      int pct = total ? (int)(done * 100ULL / total) : 0;
      if (pct == last) return;
      last = pct;
      Oled::updating(pct > 99 ? 99 : pct);
      Oled::loop();
    });
    ArduinoOTA.onEnd([]() {
      Dbg.println("[ota] done, rebooting");
      Oled::updating(100);
      delay(210);  // past the frame interval
      Oled::loop();
    });
    ArduinoOTA.onError([](ota_error_t e) {
      Dbg.printf("[ota] error %u\n", e);
      Oled::updating(-1);
    });
#ifdef ESP8266
    ArduinoOTA.setPort(3232);  // same port as on the ESP32
    ArduinoOTA.begin(false);   // WifiMgr already runs mDNS
#else
    ArduinoOTA.begin();
#endif
    started = true;
    Dbg.println("[ota] ArduinoOTA ready on port 3232");
  }
  if (started) ArduinoOTA.handle();
}

void setup() {
#ifndef ESP8266  // there UART0 is the ONU's console
  Serial.begin(115200);
#endif
  delay(300);
  Dbg.println("\n[sys] OpenWrt Remote starting");
  pinMode(BOOT_BUTTON, INPUT_PULLUP);

  loadSettings();
  Hw::begin();
#ifdef ESP8266
  bool fsOk = LittleFS.begin();  // formats by itself when empty
  // runs inside every wait of a console job, which would otherwise freeze these
  compatPump = []() {
    WifiMgr::loop();
    Web::loop();
    Hw::loop();
    Oled::loop();
  };
#else
  bool fsOk = LittleFS.begin(true);
#endif
  if (!fsOk) Dbg.println("[fs] LittleFS mount failed");

  Oled::begin();  // before Wi-Fi, which may take 20 s to connect
  WifiMgr::begin();
  Console::begin();
  Web::begin();
  Oled::ready();
  Dbg.printf("[sys] ready, console on RX=GPIO%d TX=GPIO%d @ %lu baud\n", cfg.rxPin, cfg.txPin,
                (unsigned long)cfg.baud);
}

void loop() {
  WifiMgr::loop();
  Console::loopTick();
  Web::loop();
  otaLoop();
  checkResetButton();
  Hw::loop();
  Oled::loop();
  Proxy::loop();
  delay(2);
}
