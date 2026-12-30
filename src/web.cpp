#include "web.h"
#include <ESPAsyncWebServer.h>
#ifdef ESP8266
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif
#include "compat.h"
#include "console.h"
#include "proxy.h"
#include "hw.h"
#include "oled.h"
#include "upgrade.h"
#include "settings.h"
#include "util.h"
#include "web_ui.h"
#include "wifi_mgr.h"
#include "xfer.h"

static AsyncWebServer server(80);
static AsyncWebSocket ws("/ws");
static uint32_t rebootAt = 0;
static bool updateOk = false;

#ifndef FW_VERSION
#define FW_VERSION "1.4.0"
#endif

#ifdef ESP8266
static const size_t PUSH_BUF = 4 * 1024;    // largest /api/push body accepted
static const size_t PUSH_CHUNK = 2 * 1024;  // what the web UI sends per call
#else
static const size_t PUSH_BUF = 16 * 1024;
static const size_t PUSH_CHUNK = 12 * 1024;
#endif

// Login: a cookie session from the login page (POST /api/login). Basic auth is still accepted so
// scripts and curl keep working, but the browser never gets the WWW-Authenticate popup.
// The session token is sha256(secret:user:pass): it survives reboots and OTA, and changing the
// password (or logging out everywhere) invalidates every old session.
static String sessSecret;
static uint32_t loginFails = 0, loginLockUntil = 0;

static void loadSecret(bool rotate) {
  Preferences p;
  p.begin("owrs", false);
  sessSecret = rotate ? "" : p.getString("sec", "");
  if (sessSecret.length() < 32) {
    char b[33];
    for (int i = 0; i < 4; i++) sprintf(b + i * 8, "%08lx", (unsigned long)randomWord());
    sessSecret = b;
    p.putString("sec", sessSecret);
  }
  p.end();
}

static String sessToken() { return sha256hex(sessSecret + ":" + cfg.adminUser + ":" + cfg.adminPass).substring(0, 40); }

static bool cookieOk(AsyncWebServerRequest* r) {
  if (!r->hasHeader("Cookie")) return false;
  String c = r->header("Cookie");
  int i = c.indexOf("owr_s=");
  if (i < 0) return false;
  i += 6;
  int e = c.indexOf(';', i);
  String v = c.substring(i, e < 0 ? c.length() : e);
  v.trim();
  String t = sessToken();
  if (v.length() != t.length()) return false;
  uint8_t d = 0;  // constant-time compare
  for (size_t k = 0; k < t.length(); k++) d |= v[k] ^ t[k];
  return d == 0;
}

bool Web::authed(AsyncWebServerRequest* r) {
  if (!cfg.adminPass.length()) return true;
  if (cookieOk(r)) return true;
  return r->hasHeader("Authorization") && r->authenticate(cfg.adminUser.c_str(), cfg.adminPass.c_str());
}
using Web::authed;

static const char LOGIN_HTML[] PROGMEM = R"HTML(<!DOCTYPE html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>openwrt remote · login</title><link rel="icon" href="/favicon.svg">
<style>
:root{--bg:#c9c8c4;--dev:#e4e3df;--ink:#1f1f20;--mute:#6c6b69;--line:rgba(0,0,0,.13);--or:#ff5a1f;--nv:#1d2a4d;--field:#f3f2ee}
html.dark{--bg:#0c0c0d;--dev:#1a1a1c;--ink:#ececea;--mute:#8f8f8c;--line:rgba(255,255,255,.09);--field:#232326}
*{box-sizing:border-box}html,body{height:100%;margin:0}
body{background:var(--bg);color:var(--ink);font:13px/1.4 ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;display:grid;place-items:center;padding:16px}
.dev{width:min(340px,100%);background:var(--dev);border-radius:14px;padding:22px;box-shadow:0 1px 0 rgba(255,255,255,.4) inset,0 12px 30px rgba(0,0,0,.18)}
.top{display:flex;align-items:center;gap:10px;margin-bottom:18px}
.brand{font-weight:700;letter-spacing:.08em;text-transform:lowercase}
.led{width:8px;height:8px;border-radius:50%;background:var(--or);box-shadow:0 0 6px var(--or)}
.grille{flex:1;height:10px;background:radial-gradient(circle,var(--mute) 1px,transparent 1.4px) 0 0/6px 5px;opacity:.5}
.oled{background:#0b0b0c;color:#e9e9e6;border-radius:6px;padding:10px 12px;margin-bottom:16px;font-size:12px;letter-spacing:.06em}
.oled b{color:var(--or);font-weight:400}
label{display:block;font-size:10px;letter-spacing:.12em;text-transform:uppercase;color:var(--mute);margin:10px 0 4px}
input{width:100%;font:inherit;color:inherit;background:var(--field);border:1px solid var(--line);border-radius:6px;padding:9px 10px;outline:none}
input:focus{border-color:var(--or)}
button{margin-top:18px;width:100%;font:inherit;font-weight:700;letter-spacing:.1em;text-transform:lowercase;color:#fff;background:var(--or);border:0;border-radius:8px;padding:11px;cursor:pointer;box-shadow:0 2px 0 rgba(0,0,0,.25)}
button:active{transform:translateY(1px);box-shadow:none}button:disabled{opacity:.6}
.err{min-height:16px;margin-top:10px;font-size:11px;color:var(--or)}
</style><script>try{if(localStorage.theme==='dark'||(!localStorage.theme&&matchMedia('(prefers-color-scheme:dark)').matches))document.documentElement.className='dark'}catch(e){}</script></head>
<body><form class="dev" id="f">
<div class="top"><span class="led"></span><span class="brand">openwrt remote</span><span class="grille"></span></div>
<div class="oled">LOCKED · <b>sign in</b></div>
<label for="u">user</label><input id="u" name="user" autocomplete="username" autocapitalize="off" spellcheck="false">
<label for="p">password</label><input id="p" name="pass" type="password" autocomplete="current-password">
<button id="b">unlock</button><div class="err" id="e"></div></form>
<script>
const f=document.getElementById('f'),e=document.getElementById('e'),b=document.getElementById('b');
document.getElementById(%USERSET% ? 'p' : 'u').focus();document.getElementById('u').value=%USER%;
f.onsubmit=async ev=>{ev.preventDefault();b.disabled=true;e.textContent='';
try{const r=await fetch('/api/login',{method:'POST',body:new URLSearchParams(new FormData(f))});const j=await r.json().catch(()=>({}));
if(j.ok){history.replaceState(null,'','/'+location.hash);location.reload();return}e.textContent=j.err||('error '+r.status)}catch(x){e.textContent=x.message}
b.disabled=false;document.getElementById('p').select()};
</script></body></html>)HTML";

static void sendLogin(AsyncWebServerRequest* r) {
  String h = FPSTR(LOGIN_HTML);
  h.replace("%USERSET%", cfg.adminUser.length() ? "true" : "false");
  h.replace("%USER%", "\"" + jsonEscape(cfg.adminUser) + "\"");
  AsyncWebServerResponse* resp = r->beginResponse(200, "text/html", h);
  resp->addHeader("Cache-Control", "no-store");
  r->send(resp);
}

static bool checkAuth(AsyncWebServerRequest* r) {
  if (authed(r)) return true;
  if (r->url() == "/" || r->url() == "/index.html") {
    sendLogin(r);
  } else if (r->url().startsWith("/cgi-bin/")) {
    r->redirect("/");  // LuCI opened directly while logged out
  } else {
    AsyncWebServerResponse* resp = r->beginResponse(401, "application/json", "{\"ok\":false,\"err\":\"login required\",\"login\":true}");
    resp->addHeader("Cache-Control", "no-store");
    r->send(resp);
  }
  return false;
}

static void sendJson(AsyncWebServerRequest* r, int code, String body) {
#ifdef ESP8266
  // hand the string over instead of letting the server copy it: command output can be 7 KB
  auto b = std::make_shared<String>(std::move(body));
  AsyncWebServerResponse* resp =
      r->beginResponse("application/json", b->length(), [b](uint8_t* buf, size_t maxLen, size_t index) -> size_t {
        if (index >= b->length()) return 0;
        size_t n = std::min<size_t>(b->length() - index, maxLen);
        memcpy(buf, b->c_str() + index, n);
        return n;
      });
  resp->setCode(code);
#else
  AsyncWebServerResponse* resp = r->beginResponse(code, "application/json", body);
#endif
  resp->addHeader("Cache-Control", "no-store");
  r->send(resp);
}

static String jobJson(Job* j) {
  String s = "{\"ok\":";
  s += j->ok ? "true" : "false";
  s += ",\"code\":";
  s += j->exitCode;
  s += ",\"truncated\":";
  s += j->truncated ? "true" : "false";
  s += ",\"err\":\"" + jsonEscape(j->err) + "\",\"out\":\"";
  String o = jsonEscape(j->out);
  j->out = String();  // one copy at a time: heap is tight on the ESP8266
  o = s + o;
  o += "\"}";
  return o;
}

// POST /api/exec  cmd=<shell command>&timeout=<s>&bg=1
static void handleExec(AsyncWebServerRequest* r) {
  if (!checkAuth(r)) return;
  if (!r->hasParam("cmd", true)) {
    sendJson(r, 400, "{\"ok\":false,\"err\":\"missing cmd\"}");
    return;
  }
  auto* j = new Job();
  j->cmd = r->getParam("cmd", true)->value();
  j->background = r->hasParam("bg", true);
  j->usesHelper = j->cmd.startsWith("sh /tmp/owr.sh");
  if (r->hasParam("timeout", true)) {
    long t = r->getParam("timeout", true)->value().toInt();
    if (t > 0 && t <= 600) j->timeoutMs = t * 1000;
  }
  AsyncWebServerRequestPtr ptr = r->pause();
  j->done = [ptr](Job* job) {
    if (auto rq = ptr.lock()) sendJson(rq.get(), 200, jobJson(job));
  };
  String why;
  if (!Console::submit(j, &why)) {
    delete j;
    if (auto rq = ptr.lock()) sendJson(rq.get(), 503, "{\"ok\":false,\"err\":\"" + jsonEscape(why) + "\"}");
  }
}

// POST /api/push?path=/tmp/x&mode=new|app   body: raw bytes (<= 16 KB per call)
// Writes into a file on the ONU through the shell (base64 via ucode, or hex).
static void handlePush(AsyncWebServerRequest* r) {
  if (!checkAuth(r)) return;
  String path = r->hasParam("path") ? r->getParam("path")->value() : "";
  String mode = r->hasParam("mode") && r->getParam("mode")->value() == "new" ? "new" : "app";
  size_t len = r->contentLength();
  if (!path.startsWith("/") || path.length() > 200) {
    sendJson(r, 400, "{\"ok\":false,\"err\":\"bad path\"}");
    return;
  }
  if (len && !r->_tempObject) {
    sendJson(r, 413, "{\"ok\":false,\"err\":\"chunk too large (max " + String((unsigned)(PUSH_BUF / 1024)) + " KB)\"}");
    return;
  }
  long at = r->hasParam("at") ? r->getParam("at")->value().toInt() : 0;
  long total = r->hasParam("total") ? r->getParam("total")->value().toInt() : 0;
  Oled::web(path == Upgrade::IMAGE ? "Copying image" : "Sending file", path.substring(path.lastIndexOf('/') + 1), '*',
            total > 0 ? (int)(100.0f * at / total) : -1);
  bool b64 = Console::helperB64();
  String enc = b64 ? b64Encode((const uint8_t*)r->_tempObject, len) : hexEncode((const uint8_t*)r->_tempObject, len);
  auto* j = new Job();
  j->usesHelper = true;
  j->timeoutMs = 60000;
  j->pre.push_back("mkdir -p /tmp/owr; rm -f /tmp/owr/up");
  if (!len) j->pre.push_back(": >/tmp/owr/up");
  for (size_t i = 0; i < enc.length(); i += 380) j->pre.push_back("echo -n " + enc.substring(i, i + 380) + ">>/tmp/owr/up");
  j->cmd = "sh /tmp/owr.sh put " + shellQuote(path) + " " + mode + " " + (b64 ? "b64" : "hex");
  if (r->hasParam("at")) j->cmd += " " + String(r->getParam("at")->value().toInt()) + " " + String((unsigned)len);
  AsyncWebServerRequestPtr ptr = r->pause();
  j->done = [ptr](Job* job) {
    auto rq = ptr.lock();
    if (!rq) return;
    int p = job->out.indexOf("@@SIZE ");
    long size = p >= 0 ? job->out.substring(p + 7).toInt() : -1;
    bool ok = job->ok && job->exitCode == 0 && size >= 0;
    sendJson(rq.get(), 200, String("{\"ok\":") + (ok ? "true" : "false") + ",\"size\":" + size + ",\"err\":\"" +
                                jsonEscape(job->ok ? job->out : job->err) + "\"}");
  };
  String why;
  if (!Console::submit(j, &why)) {
    delete j;
    if (auto rq = ptr.lock()) sendJson(rq.get(), 503, "{\"ok\":false,\"err\":\"" + jsonEscape(why) + "\"}");
  }
}

static void storeBody(AsyncWebServerRequest* r, uint8_t* data, size_t len, size_t index, size_t total) {
  if (total > PUSH_BUF) return;
  if (index == 0) {
    if (r->_tempObject) free(r->_tempObject);
    r->_tempObject = malloc(total + 1);
  }
  if (r->_tempObject && index + len <= total) memcpy((uint8_t*)r->_tempObject + index, data, len);
}

// favicon: a tiny grey device with a black display, an orange key and a status LED
static const char FAVICON_SVG[] PROGMEM =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
    "<rect x='4' y='2' width='56' height='60' rx='9' fill='#c9c8c3'/>"
    "<rect x='9' y='8' width='46' height='18' rx='3' fill='#0c0c0c'/>"
    "<rect x='14' y='14' width='10' height='6' rx='1' fill='#ff4f1f'/>"
    "<rect x='27' y='14' width='6' height='6' rx='1' fill='#2b8fe0'/>"
    "<rect x='36' y='14' width='14' height='6' rx='1' fill='#f3f2ed'/>"
    "<rect x='9' y='33' width='13' height='11' rx='2' fill='#1d1d1d'/>"
    "<rect x='25.5' y='33' width='13' height='11' rx='2' fill='#1d1d1d'/>"
    "<rect x='42' y='33' width='13' height='11' rx='2' fill='#ff4f1f'/>"
    "<rect x='9' y='48' width='13' height='9' rx='2' fill='#e3e2de'/>"
    "<rect x='25.5' y='48' width='13' height='9' rx='2' fill='#1d1d1d'/>"
    "<circle cx='48.5' cy='52.5' r='3' fill='#e8392c'/></svg>";

static void sendFavicon(AsyncWebServerRequest* r) {
  AsyncWebServerResponse* resp = r->beginResponse(200, "image/svg+xml", (const uint8_t*)FAVICON_SVG, sizeof(FAVICON_SVG) - 1);
  resp->addHeader("Cache-Control", "public, max-age=604800");
  r->send(resp);
}

static String oledCfgJson() {
  return String(",\"oledFlip\":") + (cfg.oledFlip ? "true" : "false") + ",\"clock12\":" + (cfg.clock12 ? "true" : "false") + ",\"oled\":" + String(cfg.oled) + ",\"sdaPin\":" + String(cfg.sdaPin) + ",\"sclPin\":" + String(cfg.sclPin) + ",\"oledBright\":" + String(cfg.oledBright) + ",\"oledNight\":" + String(cfg.oledNight) + ",\"nightFrom\":" + String(cfg.nightFrom) + ",\"nightTo\":" + String(cfg.nightTo) + ",\"oledSecs\":" + String(cfg.oledSecs) + ",\"oledPages\":" + String(cfg.oledPages) + ",\"tzMin\":" + String(cfg.tzMin);
}

static String infoJson() {
  String s = "{\"fw\":\"" FW_VERSION "\",\"board\":\"" BOARD_NAME "\",\"limits\":{\"push\":";
  s += PUSH_CHUNK;
  s += ",\"xfer\":";
  s += Xfer::credit();
  s += "},\"uptime\":";
  s += millis() / 1000;
  s += ",\"reset\":\"" + jsonEscape(resetReason()) + "\"";
  s += ",\"heap\":";
  s += ESP.getFreeHeap();
  s += ",\"setupNeeded\":";
  s += cfg.ssid.length() ? "false" : "true";
  s += ",\"wifi\":" + WifiMgr::infoJson();
  s += ",\"console\":" + Console::statusJson();
  s += ",\"proxy\":" + Proxy::statsJson();
  s += ",\"button\":" + Hw::buttonJson();
  s += ",\"oled\":" + Oled::statusJson();
  s += ",\"cfg\":{\"hostname\":\"" + jsonEscape(cfg.hostname) + "\",\"adminUser\":\"" + jsonEscape(cfg.adminUser) +
       "\",\"adminPassSet\":" + (cfg.adminPass.length() ? "true" : "false") + ",\"onuUser\":\"" +
       jsonEscape(cfg.onuUser) + "\",\"onuPassSet\":" + (cfg.onuPass.length() ? "true" : "false") +
       ",\"baud\":" + String(cfg.baud) + ",\"rxPin\":" + String(cfg.rxPin) + ",\"txPin\":" + String(cfg.txPin) +
       ",\"lowTxPower\":" + (cfg.lowTxPower ? "true" : "false") + ",\"quietKernel\":" +
       (cfg.quietKernel ? "true" : "false") + ",\"luciCache\":" + (cfg.luciCache ? "true" : "false") + ",\"autoSwap\":" + (cfg.autoSwap ? "true" : "false") +
       ",\"btnPin\":" + String(cfg.btnPin) + ",\"actLed\":" + (cfg.actLed ? "true" : "false") +
       oledCfgJson() +
       ",\"ssid\":\"" + jsonEscape(cfg.ssid) + "\"}";
  s += "}";
  return s;
}

static void handleSettings(AsyncWebServerRequest* r) {
  if (!checkAuth(r)) return;
  auto arg = [r](const char* n, String& dst, bool keepIfEmpty = false) {
    if (!r->hasParam(n, true)) return false;
    String v = r->getParam(n, true)->value();
    if (keepIfEmpty && !v.length()) return false;
    dst = v;
    return true;
  };
  String oldSsid = cfg.ssid, oldPass = cfg.wifiPass;
  uint32_t oldBaud = cfg.baud;
  int oldRx = cfg.rxPin, oldTx = cfg.txPin;
  String oldHost = cfg.hostname;

  arg("ssid", cfg.ssid);
  arg("wifiPass", cfg.wifiPass, true);
  if (r->hasParam("wifiPassClear", true)) cfg.wifiPass = "";
  arg("hostname", cfg.hostname);
  arg("adminUser", cfg.adminUser);
  arg("adminPass", cfg.adminPass, true);
  if (r->hasParam("adminPassClear", true)) cfg.adminPass = "";
  String ap;
  if (arg("apPass", ap, true) && ap.length() >= 8) cfg.apPass = ap;
  arg("onuUser", cfg.onuUser);
  arg("onuPass", cfg.onuPass, true);
  if (r->hasParam("onuPassClear", true)) cfg.onuPass = "";
  String v;
  if (arg("baud", v) && v.toInt() >= 9600) cfg.baud = v.toInt();
#ifndef ESP8266  // fixed pins there (an imported ESP32 backup may carry others)
  if (arg("rxPin", v)) cfg.rxPin = v.toInt();
  if (arg("txPin", v)) cfg.txPin = v.toInt();
#endif
  if (arg("btnPin", v)) cfg.btnPin = v.length() ? v.toInt() : -1;
  auto num = [&](const char* n, int& dst, int lo, int hi) {
    if (arg(n, v) && v.length() && v.toInt() >= lo && v.toInt() <= hi) dst = v.toInt();
  };
  num("oled", cfg.oled, Oled::OFF, Oled::SSD1306);
  num("sdaPin", cfg.sdaPin, 0, 48);
  num("sclPin", cfg.sclPin, 0, 48);
  num("oledBright", cfg.oledBright, 1, 3);
  num("oledNight", cfg.oledNight, 0, 2);
  num("nightFrom", cfg.nightFrom, 0, 1439);
  num("nightTo", cfg.nightTo, 0, 1439);
  num("oledSecs", cfg.oledSecs, 0, 600);
  num("oledPages", cfg.oledPages, 1, 127);
  num("tzMin", cfg.tzMin, -840, 840);
  if (r->hasParam("flags", true)) {  // checkboxes are only sent when ticked
    cfg.lowTxPower = r->hasParam("lowTxPower", true);
    cfg.quietKernel = r->hasParam("quietKernel", true);
    cfg.luciCache = r->hasParam("luciCache", true);
    cfg.autoSwap = r->hasParam("autoSwap", true);
    cfg.actLed = r->hasParam("actLed", true);
    cfg.oledFlip = r->hasParam("oledFlip", true);
    cfg.clock12 = r->hasParam("clock12", true);
  }
  if (!cfg.hostname.length()) cfg.hostname = "openwrt-remote";
  saveSettings();
  Console::forceRelogin();
  Oled::web("Saved", "settings");

  bool reboot = cfg.ssid != oldSsid || cfg.wifiPass != oldPass || cfg.baud != oldBaud || cfg.rxPin != oldRx ||
                cfg.txPin != oldTx || cfg.hostname != oldHost;
  if (reboot) rebootAt = millis() + 1500;
  sendJson(r, 200, String("{\"ok\":true,\"reboot\":") + (reboot ? "true" : "false") + "}");
}

static String updateError() {
#ifdef ESP8266
  return Update.getErrorString();
#else
  return Update.errorString();
#endif
}

// ESP8266 and ESP32 images share the 0xE9 magic. The ESP32 updater checks the chip id itself, the
// ESP8266 one doesn't and would flash a brick: look at the entry point, 0x4010xxxx there.
static bool imageOk(const uint8_t* d, size_t len) {
  if (len < 8 || d[0] != 0xE9) return false;
#ifdef ESP8266
  return d[7] == 0x40 && d[6] == 0x10;
#else
  return true;
#endif
}

static void onWsEvent(AsyncWebSocket*, AsyncWebSocketClient* client, AwsEventType type, void* arg, uint8_t* data,
                      size_t len) {
  if (type == WS_EVT_DATA) {
    if (len) Console::termInput(data, len);
  } else if (type == WS_EVT_CONNECT) {
    const char* hello = "\r\n\x1b[36m[OpenWrt Remote] connected to the ONU console - press Enter\x1b[0m\r\n";
    client->binary((const uint8_t*)hello, strlen(hello));
  }
}

namespace Web {

void begin() {
  ws.onEvent(onWsEvent);
  ws.setFilter([](AsyncWebServerRequest* r) { return authed(r); });
  server.addHandler(&ws);
  Xfer::begin(server);

  Console::setTermOutput([](const uint8_t* d, size_t n) { ws.binaryAll(d, n); }, []() { return (size_t)ws.count(); });

  loadSecret(false);
  server.on("/api/login", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (loginLockUntil && (int32_t)(millis() - loginLockUntil) < 0) {
      sendJson(r, 429, "{\"ok\":false,\"err\":\"too many tries · wait " + String((loginLockUntil - millis()) / 1000 + 1) + " s\"}");
      return;
    }
    String u = r->hasParam("user", true) ? r->getParam("user", true)->value() : "";
    String p = r->hasParam("pass", true) ? r->getParam("pass", true)->value() : "";
    if (cfg.adminPass.length() && !(u == cfg.adminUser && p == cfg.adminPass)) {
      loginFails++;
      if (loginFails >= 3) loginLockUntil = millis() + min<uint32_t>(1000u << min<uint32_t>(loginFails - 3, 5), 30000);
      sendJson(r, 401, "{\"ok\":false,\"err\":\"wrong user or password\"}");
      return;
    }
    loginFails = 0;
    loginLockUntil = 0;
    AsyncWebServerResponse* resp = r->beginResponse(200, "application/json", "{\"ok\":true}");
    resp->addHeader("Cache-Control", "no-store");
    resp->addHeader("Set-Cookie", "owr_s=" + sessToken() + "; Path=/; Max-Age=2592000; HttpOnly; SameSite=Strict");
    r->send(resp);
  });
  server.on("/api/logout", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (r->hasParam("all", true) && authed(r)) loadSecret(true);  // signs out every browser
    AsyncWebServerResponse* resp = r->beginResponse(200, "application/json", "{\"ok\":true}");
    resp->addHeader("Set-Cookie", "owr_s=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict");
    r->send(resp);
  });

  server.on("/", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    Oled::web("Web opened", r->client()->remoteIP().toString());
    AsyncWebServerResponse* resp = r->beginResponse(200, "text/html", INDEX_HTML_GZ, INDEX_HTML_GZ_LEN);
    resp->addHeader("Content-Encoding", "gzip");
    resp->addHeader("Cache-Control", "no-cache");
    r->send(resp);
  });

  server.on("/favicon.svg", HTTP_GET, sendFavicon);
  server.on("/favicon.ico", HTTP_GET, sendFavicon);

  server.on("/api/info", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    sendJson(r, 200, infoJson());
  });

  server.on("/api/scan", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    sendJson(r, 200, WifiMgr::scanJson());
  });

  server.on("/api/exec", HTTP_POST, handleExec);
  server.on("/api/settings", HTTP_POST, handleSettings);

  server.on("/api/push", HTTP_POST, handlePush, nullptr, storeBody);

  server.on("/api/pull", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    String path = r->hasParam("path") ? r->getParam("path")->value() : "";
    if (!path.startsWith("/")) {
      r->send(400, "text/plain", "bad path");
      return;
    }
    Oled::web("Reading file", path.substring(path.lastIndexOf('/') + 1), '*');
    Proxy::pull(r, path);
  });

  // maintenance mode: raw=1 stops all automatic console use
  server.on("/api/mode", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    bool raw = r->hasParam("raw", true) && r->getParam("raw", true)->value() == "1";
    Console::setRawMode(raw);
    Oled::web("Manual", raw ? "console is yours" : "off", raw ? '!' : 'v');
    sendJson(r, 200, "{\"ok\":true}");
  });

  server.on("/api/uboot/catch", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    if (Upgrade::active()) {
      sendJson(r, 409, "{\"ok\":false,\"err\":\"the ONU is being upgraded\"}");
      return;
    }
    Console::catchUboot(r->hasParam("reboot", true));
    Oled::web("U-Boot", r->hasParam("reboot", true) ? "restarting ONU" : "power-cycle   the ONU now", '*');
    sendJson(r, 200, "{\"ok\":true}");
  });

  server.on("/api/uboot/cancel", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    Console::cancelCatch();
    Oled::web("U-Boot", "cancelled", 'x');
    sendJson(r, 200, "{\"ok\":true}");
  });

  // UART link test: line level + what comes back after pressing Enter (Enter is skipped
  // in maintenance mode, where U-Boot would repeat the last command)
  server.on("/api/linktest", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    auto* j = new Job();
    j->raw = [j](HardwareSerial& U) {
      bool driven = Console::lineProbe();
      while (U.read() >= 0) {
      }
      bool poked = !Console::rawMode();
      if (poked) U.print("\r");
      String got;
      int n = 0;
      uint32_t t = millis();
      while (millis() - t < 1500) {
        int c = U.read();
        if (c < 0) {
          vTaskDelay(2);
          continue;
        }
        n++;
        if (got.length() < 300) got += (char)c;
      }
      j->out = String("{\"ok\":true,\"driven\":") + (driven ? "true" : "false") + ",\"poked\":" +
               (poked ? "true" : "false") + ",\"bytes\":" + n + ",\"sample\":\"" + jsonEscape(got) + "\"}";
    };
    AsyncWebServerRequestPtr ptr = r->pause();
    j->done = [ptr](Job* job) {
      if (auto rq = ptr.lock()) sendJson(rq.get(), 200, job->out.length() ? job->out : "{\"ok\":false}");
    };
    String why;
    if (!Console::submit(j, &why)) {
      delete j;
      if (auto rq = ptr.lock()) sendJson(rq.get(), 503, "{\"ok\":false,\"err\":\"" + jsonEscape(why) + "\"}");
    }
  });

  // settings backup (includes passwords: it's behind the admin login). Re-import by
  // posting the same fields to /api/settings, which the Setup page does for you.
  // reversed TX/RX: detect (fix=1 swaps in software when found) / swap manually
  auto wiringRoute = [](AsyncWebServerRequest* r, bool swap) {
    if (!checkAuth(r)) return;
    bool fix = r->hasParam("fix", true);
    auto* j = new Job();
    j->raw = [j, swap, fix](HardwareSerial&) {
      if (swap) {
#ifdef ESP8266
        j->out = "the ESP8266's UART pins are fixed: swap the two wires instead";
        return;
#endif
        Console::swapPins();
        j->out = "swapped: now RX=GPIO" + String(cfg.rxPin) + " TX=GPIO" + String(cfg.txPin);
      } else {
        j->out = Console::wiringDetect(fix);
      }
    };
    AsyncWebServerRequestPtr ptr = r->pause();
    j->done = [ptr](Job* job) {
      if (auto rq = ptr.lock())
        sendJson(rq.get(), 200, "{\"ok\":true,\"msg\":\"" + jsonEscape(job->out) + "\",\"rxPin\":" +
                                    String(cfg.rxPin) + ",\"txPin\":" + String(cfg.txPin) + "}");
    };
    String why;
    if (!Console::submit(j, &why)) {
      delete j;
      if (auto rq = ptr.lock()) sendJson(rq.get(), 503, "{\"ok\":false,\"err\":\"" + jsonEscape(why) + "\"}");
    }
  };
  server.on("/api/wiring/detect", HTTP_POST, [wiringRoute](AsyncWebServerRequest* r) { wiringRoute(r, false); });
  server.on("/api/wiring/swap", HTTP_POST, [wiringRoute](AsyncWebServerRequest* r) { wiringRoute(r, true); });

  server.on("/api/settings/export", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    String s = "{\"ssid\":\"" + jsonEscape(cfg.ssid) + "\",\"wifiPass\":\"" + jsonEscape(cfg.wifiPass) +
               "\",\"hostname\":\"" + jsonEscape(cfg.hostname) + "\",\"adminUser\":\"" + jsonEscape(cfg.adminUser) +
               "\",\"adminPass\":\"" + jsonEscape(cfg.adminPass) + "\",\"apPass\":\"" + jsonEscape(cfg.apPass) +
               "\",\"onuUser\":\"" + jsonEscape(cfg.onuUser) + "\",\"onuPass\":\"" + jsonEscape(cfg.onuPass) +
               "\",\"baud\":\"" + String(cfg.baud) + "\",\"rxPin\":\"" + String(cfg.rxPin) + "\",\"txPin\":\"" +
               String(cfg.txPin) + "\",\"lowTxPower\":" + (cfg.lowTxPower ? "true" : "false") +
               ",\"quietKernel\":" + (cfg.quietKernel ? "true" : "false") + ",\"luciCache\":" +
               (cfg.luciCache ? "true" : "false") + ",\"autoSwap\":" + (cfg.autoSwap ? "true" : "false") +
               ",\"btnPin\":\"" + String(cfg.btnPin) + "\",\"actLed\":" + (cfg.actLed ? "true" : "false") +
               oledCfgJson() +
               ",\"fw\":\"" FW_VERSION "\"}";
    AsyncWebServerResponse* resp = r->beginResponse(200, "application/json", s);
    resp->addHeader("Content-Disposition", "attachment; filename=\"openwrt-remote-settings.json\"");
    r->send(resp);
  });

  server.on("/api/reboot", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    rebootAt = millis() + 800;
    Oled::web("Restarting", "this remote", '*');
    sendJson(r, 200, "{\"ok\":true}");
  });

  server.on("/api/factory-reset", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    factoryReset();
    rebootAt = millis() + 800;
    sendJson(r, 200, "{\"ok\":true}");
  });

  server.on("/api/oled/next", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    Oled::next();
    sendJson(r, 200, "{\"ok\":true}");
  });

  // what the web UI is doing: t = title, a = text, m = mark; or page = the display page of the opened tab
  server.on("/api/oled/event", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    if (r->hasParam("page", true)) Oled::show(r->getParam("page", true)->value().toInt());
    if (r->hasParam("t", true)) {
      String m = r->hasParam("m", true) ? r->getParam("m", true)->value() : String("v");
      Oled::web(r->getParam("t", true)->value().c_str(), r->hasParam("a", true) ? r->getParam("a", true)->value() : String(), m[0]);
    }
    sendJson(r, 200, "{\"ok\":true}");
  });

  server.on("/api/time", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    if (r->hasParam("utc", true) && r->hasParam("tz", true))
      Oled::setClock(strtoul(r->getParam("utc", true)->value().c_str(), nullptr, 10), r->getParam("tz", true)->value().toInt());
    sendJson(r, 200, "{\"ok\":true}");
  });

  server.on("/api/sysupgrade", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    sendJson(r, 200, Upgrade::json());
  });

  server.on("/api/sysupgrade", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    String why;
    bool keep = !(r->hasParam("keep", true) && r->getParam("keep", true)->value() == "0");
    bool ok = Upgrade::start(keep, &why);
    sendJson(r, ok ? 200 : 503, ok ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"" + jsonEscape(why) + "\"}");
  });

  server.on("/api/relogin", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    Console::forceRelogin();
    sendJson(r, 200, "{\"ok\":true}");
  });

  // ONU reset button: action=tap|factory|down|up|press (&ms=)
  server.on("/api/button", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    String a = r->hasParam("action", true) ? r->getParam("action", true)->value() : String("tap");
    String why;
    bool ok = true;
    if (Upgrade::active() && a != "up") {  // a reset while flash is written could brick the ONU
      ok = false;
      why = "the ONU is being upgraded";
    } else if (a == "down") Hw::down();
    else if (a == "up") Hw::up();
    else if (a == "factory") ok = Hw::press(7000, &why);
    else if (a == "press") ok = Hw::press(r->hasParam("ms", true) ? r->getParam("ms", true)->value().toInt() : 300, &why);
    else ok = Hw::press(300, &why);
    if (!ok) Oled::web("Reset key", "refused", 'x');
    else if (a == "tap") Oled::web("Rebooting", "the ONU", '*');
    else if (a == "factory") Oled::web("Resetting", "ONU settings  are erased", '!');
    else Oled::web("Reset key", a == "up" ? "released" : "held down", a == "up" ? 'v' : '!');
    sendJson(r, ok ? 200 : 400, ok ? "{\"ok\":true,\"button\":" + Hw::buttonJson() + "}"
                                   : "{\"ok\":false,\"err\":\"" + jsonEscape(why) + "\"}");
  });

  server.on("/api/luci/preload", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    String why;
    bool ok = Proxy::preload(&why);
    sendJson(r, ok ? 200 : 409, ok ? String("{\"ok\":true}") : "{\"ok\":false,\"err\":\"" + jsonEscape(why) + "\"}");
  });

  server.on("/api/cache/clear", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!checkAuth(r)) return;
    Proxy::clearCache();
    sendJson(r, 200, "{\"ok\":true}");
  });

  // firmware update (OTA) - upload the firmware.bin built for this board
  server.on(
      "/api/update", HTTP_POST,
      [](AsyncWebServerRequest* r) {
        if (!checkAuth(r)) return;
        bool ok = updateOk && !Update.hasError();
        String err = Update.isRunning() || Update.hasError() ? updateError()
                                                             : String("not an app image for this board: upload " FW_BIN_PATH);
        sendJson(r, ok ? 200 : 500, ok ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"" + jsonEscape(err) + "\"}");
        if (ok) rebootAt = millis() + 1500;
      },
      [](AsyncWebServerRequest* r, const String& filename, size_t index, uint8_t* data, size_t len, bool final) {
        if (!authed(r)) return;
        if (index == 0) {
          updateOk = false;
          Dbg.printf("[ota] %s\n", filename.c_str());
          // firmware.factory.bin / bootloader images would not boot from an app slot
          if (filename.indexOf("factory") >= 0 || filename.indexOf("bootloader") >= 0 ||
              filename.indexOf("partitions") >= 0 || !imageOk(data, len)) {
            Dbg.println("[ota] rejected: not an app image for this board (use firmware.bin)");
            return;
          }
#ifdef ESP8266
          Update.runAsync(true);  // we are in a network callback: the updater must not yield
          size_t room = (ESP.getFreeSketchSpace() - 0x1000) & 0xFFFFF000;
#else
          size_t room = UPDATE_SIZE_UNKNOWN;
#endif
          if (!Update.begin(room, U_FLASH)) Update.printError(Dbg);
        }
        if (Update.isRunning() && Update.write(data, len) != len) Update.printError(Dbg);
        size_t total = r->contentLength();
        int pct = Update.isRunning() && total ? (int)((index + len) * 100ULL / total) : -1;
        Oled::updating(pct > 99 ? 99 : pct);
        if (final) {
          updateOk = Update.end(true);
          Oled::updating(updateOk ? 100 : -1);  // 100 stays on the display until the restart
          if (!updateOk) Update.printError(Dbg);
        }
      });

  // LuCI request bodies (JSON for /ubus etc.) land here
  server.onRequestBody([](AsyncWebServerRequest* r, uint8_t* data, size_t len, size_t index, size_t total) {
    if (Proxy::isProxyPath(r->url())) Proxy::bodyChunk(r, data, len, index, total);
  });

  server.onNotFound([](AsyncWebServerRequest* r) {
    String url = r->url();
    if (Proxy::isProxyPath(url)) {
      if (!checkAuth(r)) return;
      Proxy::handle(r);
      return;
    }
    // captive portal: send everything else on the setup AP to the UI
    if (WifiMgr::apActive() && r->client()->localIP() == WiFi.softAPIP()) {
      r->redirect(String("http://") + WiFi.softAPIP().toString() + "/");
      return;
    }
    r->send(404, "text/plain", "Not found");
  });

  Proxy::begin();
  server.begin();
}

void loop() {
  static uint32_t lastClean = 0;
  if (millis() - lastClean > 1000) {
    ws.cleanupClients();
    lastClean = millis();
  }
  if (rebootAt && (int32_t)(millis() - rebootAt) > 0) {
    Dbg.println("[sys] rebooting");
    delay(100);
    ESP.restart();
  }
}

}  // namespace Web
