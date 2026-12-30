#include "wifi_mgr.h"
#include "oled.h"
#include "settings.h"
#include "util.h"
#include <DNSServer.h>
#include "compat.h"
#ifdef ESP8266
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#else
#include <ESPmDNS.h>
#include <WiFi.h>
#endif

static DNSServer dns;
static bool apOn = false;
static bool mdnsOn = false;
static uint32_t lastAttempt = 0;
static uint32_t connectedSince = 0;
static uint32_t disconnectedSince = 0;
static String apSsid;

static void applyTxPower() {
#ifdef ESP8266
  WiFi.setSleepMode(WIFI_NONE_SLEEP);  // modem sleep makes the web UI sluggish
  if (cfg.lowTxPower) WiFi.setOutputPower(8.5);
#else
  if (cfg.lowTxPower) WiFi.setTxPower(WIFI_POWER_8_5dBm);
#endif
}

static void startAP() {
  if (apOn) return;
  WiFi.mode(cfg.ssid.length() ? WIFI_AP_STA : WIFI_AP);
  applyTxPower();
  WiFi.softAP(apSsid.c_str(), cfg.apPass.c_str());
  delay(100);
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", WiFi.softAPIP());
  apOn = true;
  Dbg.printf("[wifi] setup AP '%s' (pass '%s') at %s\n", apSsid.c_str(), cfg.apPass.c_str(),
                WiFi.softAPIP().toString().c_str());
}

static void stopAP() {
  if (!apOn) return;
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  apOn = false;
  Dbg.println("[wifi] setup AP off");
}

static void startMdns() {
  if (mdnsOn) return;
  if (MDNS.begin(cfg.hostname.c_str())) {
    MDNS.addService("http", "tcp", 80);
    MDNS.addService("arduino", "tcp", 3232);
    mdnsOn = true;
  }
}

namespace WifiMgr {

void begin() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[32];
  snprintf(buf, sizeof(buf), "OpenWrtRemote-%02X%02X", mac[4], mac[5]);
  apSsid = buf;

  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
#ifdef ESP8266
  WiFi.hostname(cfg.hostname);
#else
  WiFi.setHostname(cfg.hostname.c_str());
#endif

  if (!cfg.ssid.length()) {
    startAP();
    return;
  }
  WiFi.mode(WIFI_STA);
  applyTxPower();
  WiFi.begin(cfg.ssid.c_str(), cfg.wifiPass.c_str());
  Dbg.printf("[wifi] connecting to '%s'", cfg.ssid.c_str());
  uint32_t t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < 20000) {
    for (int i = 0; i < 50; i++) {  // 250 ms, the boot animation runs meanwhile
      Oled::loop();
      delay(5);
    }
    Dbg.print('.');
  }
  Dbg.println();
  lastAttempt = millis();
  if (WiFi.status() == WL_CONNECTED) {
    connectedSince = millis();
    Dbg.printf("[wifi] connected, IP %s\n", WiFi.localIP().toString().c_str());
    startMdns();
  } else {
    Dbg.println("[wifi] could not connect, starting setup AP");
    startAP();
  }
}

void loop() {
  if (apOn) dns.processNextRequest();
#ifdef ESP8266
  if (mdnsOn) MDNS.update();
#endif
  bool up = WiFi.status() == WL_CONNECTED;

  if (up) {
    disconnectedSince = 0;
    if (!connectedSince) {
      connectedSince = millis();
      Dbg.printf("[wifi] connected, IP %s\n", WiFi.localIP().toString().c_str());
      startMdns();
    }
    // the setup AP turns itself off 3 minutes after the station connected, once nobody uses it
    if (apOn && millis() - connectedSince > 180000 && WiFi.softAPgetStationNum() == 0) stopAP();
    return;
  }

  connectedSince = 0;
  if (!cfg.ssid.length()) return;
  if (!disconnectedSince) disconnectedSince = millis();
  if (!apOn && millis() - disconnectedSince > 60000) startAP();

  // retry the station connect, but don't disturb someone using the setup AP
  if (apOn && millis() - lastAttempt > 30000 && WiFi.softAPgetStationNum() == 0) {
    lastAttempt = millis();
    WiFi.begin(cfg.ssid.c_str(), cfg.wifiPass.c_str());
  }
}

bool apActive() { return apOn; }
bool staConnected() { return WiFi.status() == WL_CONNECTED; }
String apName() { return apSsid; }

#ifdef ESP8266
static const int AUTH_OPEN = ENC_TYPE_NONE;
#else
static const int AUTH_OPEN = WIFI_AUTH_OPEN;
#endif

String scanJson() {
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return "{\"running\":true}";
  if (n == WIFI_SCAN_FAILED || n < 0) {
    WiFi.scanNetworks(true, false);
    return "{\"running\":true}";
  }
  String s = "{\"running\":false,\"nets\":[";
  for (int i = 0; i < n; i++) {
    if (i) s += ',';
    s += "{\"ssid\":\"" + jsonEscape(WiFi.SSID(i)) + "\",\"rssi\":" + String(WiFi.RSSI(i)) +
         ",\"ch\":" + String(WiFi.channel(i)) +
         ",\"open\":" + (WiFi.encryptionType(i) == AUTH_OPEN ? "true" : "false") + "}";
  }
  s += "]}";
  WiFi.scanDelete();
  return s;
}

String infoJson() {
  String s = "{\"sta\":";
  s += staConnected() ? "true" : "false";
  s += ",\"ssid\":\"" + jsonEscape(cfg.ssid) + "\"";
  s += ",\"ip\":\"" + WiFi.localIP().toString() + "\"";
  s += ",\"rssi\":" + String(staConnected() ? WiFi.RSSI() : 0);
  s += ",\"ap\":";
  s += apOn ? "true" : "false";
  s += ",\"apName\":\"" + jsonEscape(apSsid) + "\"";
  s += ",\"apIp\":\"" + WiFi.softAPIP().toString() + "\"";
  s += ",\"host\":\"" + jsonEscape(cfg.hostname) + "\"";
  s += ",\"mac\":\"" + WiFi.macAddress() + "\"}";
  return s;
}

}  // namespace WifiMgr
