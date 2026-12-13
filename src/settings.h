#pragma once
#include <Arduino.h>

// Default UART pins to the ONU console. GPIO20/21 are the C3's UART0 pins, and the
// ROM bootloader prints its banner on GPIO21 at every reset, which would be typed
// into the ONU shell. So the default is two plain GPIOs.
#define DEFAULT_ONU_RX_PIN 3   // ESP RX  <- ONU TX
#define DEFAULT_ONU_TX_PIN 4   // ESP TX  -> ONU RX
#define LED_PIN 8              // Super Mini blue LED (active low)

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
};

extern Settings cfg;

void loadSettings();
void saveSettings();
void factoryReset();
