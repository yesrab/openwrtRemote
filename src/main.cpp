// OpenWrt Remote
// ESP32-C3 Super Mini wired to the serial console of a VSOL V2802RH running OpenWrt.
// Gives a web dashboard (PON, LAN1/LAN2), a web terminal, and LuCI tunnelled over the UART.

#include <Arduino.h>
#include <LittleFS.h>
#include "console.h"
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

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n[sys] OpenWrt Remote starting");
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, HIGH);
  pinMode(BOOT_BUTTON, INPUT_PULLUP);

  loadSettings();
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
  checkResetButton();
  delay(2);
}
