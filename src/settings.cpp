#include "settings.h"
#include "compat.h"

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
  cfg.lowTxPower  = prefs.getBool("lowtx", DEFAULT_LOW_TX);
  cfg.quietKernel = prefs.getBool("quiet", true);
  cfg.luciCache   = prefs.getBool("lcache", true);
  cfg.autoSwap    = prefs.getBool("aswap", true);
  cfg.btnPin      = prefs.getInt("btn", DEFAULT_BTN_PIN);
  cfg.actLed      = prefs.getBool("aled", true);
  cfg.oled        = prefs.getInt("oled", 1);
  cfg.sdaPin      = prefs.getInt("sda", DEFAULT_SDA_PIN);
  cfg.sclPin      = prefs.getInt("scl", DEFAULT_SCL_PIN);
  cfg.oledFlip    = prefs.getBool("oflip", false);
  cfg.oledBright  = prefs.getInt("obri", 2);
  cfg.oledNight   = prefs.getInt("onig", 1);
  cfg.nightFrom   = prefs.getInt("onf", 1320);
  cfg.nightTo     = prefs.getInt("ont", 420);
  cfg.oledSecs    = prefs.getInt("osec", 7);
  cfg.oledPages   = prefs.getInt("opag", 127);
  cfg.clock12     = prefs.getBool("c12", false);
  cfg.onuBoard    = prefs.getString("board", "");
  cfg.tzMin       = prefs.getInt("tz", 0);
  prefs.end();
#ifdef ESP8266
  cfg.rxPin = DEFAULT_ONU_RX_PIN;  // fixed in hardware
  cfg.txPin = DEFAULT_ONU_TX_PIN;
#endif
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
  prefs.putInt("oled", cfg.oled);
  prefs.putInt("sda", cfg.sdaPin);
  prefs.putInt("scl", cfg.sclPin);
  prefs.putBool("oflip", cfg.oledFlip);
  prefs.putInt("obri", cfg.oledBright);
  prefs.putInt("onig", cfg.oledNight);
  prefs.putInt("onf", cfg.nightFrom);
  prefs.putInt("ont", cfg.nightTo);
  prefs.putInt("osec", cfg.oledSecs);
  prefs.putInt("opag", cfg.oledPages);
  prefs.putInt("tz", cfg.tzMin);
  prefs.putBool("c12", cfg.clock12);
  prefs.putString("board", cfg.onuBoard);
  prefs.end();
}

void factoryReset() {
  prefs.begin("owr", false);
  prefs.clear();
  prefs.end();
}
