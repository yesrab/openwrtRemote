#include "settings.h"
#include <Preferences.h>

Settings cfg;
static Preferences prefs;

void loadSettings() {
  prefs.begin("owr", true);
  cfg.ssid        = prefs.getString("ssid", "");
  cfg.wifiPass    = prefs.getString("wpass", "");
  cfg.hostname    = prefs.getString("host", "openwrt-remote");
  cfg.adminUser   = prefs.getString("auser", "admin");
  cfg.adminPass   = prefs.getString("apass", "");
  cfg.apPass      = prefs.getString("appass", "openwrt123");
  cfg.onuUser     = prefs.getString("ouser", "root");
  cfg.onuPass     = prefs.getString("opass", "");
  cfg.baud        = prefs.getUInt("baud", 115200);
  cfg.rxPin       = prefs.getInt("rx", DEFAULT_ONU_RX_PIN);
  cfg.txPin       = prefs.getInt("tx", DEFAULT_ONU_TX_PIN);
  cfg.lowTxPower  = prefs.getBool("lowtx", true);
  cfg.quietKernel = prefs.getBool("quiet", true);
  cfg.luciCache   = prefs.getBool("lcache", true);
  cfg.autoSwap    = prefs.getBool("aswap", true);
  cfg.btnPin      = prefs.getInt("btn", DEFAULT_BTN_PIN);
  cfg.actLed      = prefs.getBool("aled", true);
  cfg.btnFet      = prefs.getBool("bfet", false);
  prefs.end();
  if (cfg.apPass.length() < 8) cfg.apPass = "openwrt123";
}

void saveSettings() {
  prefs.begin("owr", false);
  prefs.putString("ssid", cfg.ssid);
  prefs.putString("wpass", cfg.wifiPass);
  prefs.putString("host", cfg.hostname);
  prefs.putString("auser", cfg.adminUser);
  prefs.putString("apass", cfg.adminPass);
  prefs.putString("appass", cfg.apPass);
  prefs.putString("ouser", cfg.onuUser);
  prefs.putString("opass", cfg.onuPass);
  prefs.putUInt("baud", cfg.baud);
  prefs.putInt("rx", cfg.rxPin);
  prefs.putInt("tx", cfg.txPin);
  prefs.putBool("lowtx", cfg.lowTxPower);
  prefs.putBool("quiet", cfg.quietKernel);
  prefs.putBool("lcache", cfg.luciCache);
  prefs.putBool("aswap", cfg.autoSwap);
  prefs.putInt("btn", cfg.btnPin);
  prefs.putBool("aled", cfg.actLed);
  prefs.putBool("bfet", cfg.btnFet);
  prefs.end();
}

void factoryReset() {
  prefs.begin("owr", false);
  prefs.clear();
  prefs.end();
}
