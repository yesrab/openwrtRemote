#pragma once
#include <Arduino.h>

#ifdef ESP8266
// NodeMCU: the only full UART, moved off the USB chip's pins with Serial.swap(). These two are
// fixed in hardware. GPIO1/3 are not an option: USB sits on them and the ROM boot log is printed there.
#define DEFAULT_ONU_RX_PIN 13  // D7  <- ONU TX
#define DEFAULT_ONU_TX_PIN 15  // D8  -> ONU RX
#define LED_PIN 2              // D4, ESP-12 module blue LED (active low)
#define DEFAULT_BTN_PIN 5      // D1  -> ONU reset button pad (the 3.3 V side)
#define DEFAULT_SDA_PIN 4      // D2  -> OLED SDA
#define DEFAULT_SCL_PIN 14     // D5  -> OLED SCL
#define BOOT_BUTTON 0          // FLASH button
#define DEFAULT_LOW_TX false
#else
// Default UART pins to the ONU console. GPIO20/21 are the C3's UART0 pins, and the
// ROM bootloader prints its banner on GPIO21 at every reset, which would be typed
// into the ONU shell. So the default is two plain GPIOs.
#define DEFAULT_ONU_RX_PIN 3   // ESP RX  <- ONU TX
#define DEFAULT_ONU_TX_PIN 4   // ESP TX  -> ONU RX
#define LED_PIN 8              // Super Mini blue LED (active low)
#define DEFAULT_BTN_PIN 5      // -> ONU reset button pad (the 3.3 V side)
#define DEFAULT_SDA_PIN 6      // -> OLED SDA
#define DEFAULT_SCL_PIN 7      // -> OLED SCL
#define BOOT_BUTTON 9
#define DEFAULT_LOW_TX true
#endif

struct Settings {
  String ssid;
  String wifiPass;
  String hostname;     // also mDNS name: <hostname>.local
  String adminUser;    // HTTP basic auth for this web UI
  String adminPass;    // empty = no auth (not recommended)
  String apPass;       // password of the setup access point (>= 8 chars)
  String onuUser;      // OpenWrt console login
  String onuPass;
  uint32_t baud;
  int rxPin;
  int txPin;
  bool lowTxPower;     // many C3 Super Mini boards only associate with reduced TX power
  bool quietKernel;    // run "dmesg -n 1" after login so kernel logs don't corrupt transfers
  bool luciCache;      // cache /luci-static files in flash
  bool autoSwap;       // reversed TX/RX detected -> swap the pins in software and save
  int btnPin;          // GPIO wired to the ONU's reset button, -1 = none
  bool actLed;         // blue LED flickers on console activity
  int oled;            // status display: Oled::OFF / AUTO / SH1106 / SSD1306
  int sdaPin;
  int sclPin;
  bool oledFlip;       // rotated by 180 degrees
  int oledBright;      // 1 low, 2 normal, 3 full
  int oledNight;       // 0 same as by day, 1 dim, 2 off
  int nightFrom;       // minutes after midnight
  int nightTo;
  int oledSecs;        // seconds per page, 0 = stay
  int oledPages;       // bit mask, see scenes[] in oled.cpp
  bool clock12;        // 12-hour clock
  String onuBoard;     // last ONU seen (OpenWrt board name), picks the boot logo
  int tzMin;           // local time minus UTC, set by the browser
};

extern Settings cfg;

void loadSettings();
void saveSettings();
void factoryReset();
