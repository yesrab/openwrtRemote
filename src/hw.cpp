#include "hw.h"
#include "console.h"
#include "settings.h"
#include "wifi_mgr.h"

static volatile bool pressing = false;
static uint32_t releaseAt = 0;
static uint32_t lastProbe = 0;
static const char* lineState = "unknown";  // released / pressed / unwired / high / off
static uint32_t presses = 0;
static uint32_t handSince = 0;

#ifdef ESP8266
// 6-11 are the flash chip, 0/2/15 are strapping pins, 1/3 are USB, 16 has no open drain
static bool pinOk() {
  int p = cfg.btnPin;
  return p == 4 || p == 5 || p == 12 || p == 14;
}
#else
static bool pinOk() { return cfg.btnPin >= 0 && cfg.btnPin <= 21 && cfg.btnPin != cfg.rxPin && cfg.btnPin != cfg.txPin && cfg.btnPin != LED_PIN; }
#endif

static int lastPin = -1;

static void releasePin() {
  if (lastPin >= 0 && lastPin != cfg.btnPin) pinMode(lastPin, INPUT);  // pin changed in Setup: let go of the old one
  lastPin = pinOk() ? cfg.btnPin : -1;
  if (pinOk()) pinMode(cfg.btnPin, INPUT);
  pressing = false;
  releaseAt = 0;
}

static void pressPin() {
  if (!pinOk()) return;
  pinMode(cfg.btnPin, OUTPUT_OPEN_DRAIN);
  digitalWrite(cfg.btnPin, LOW);
  pressing = true;
  handSince = 0;
  presses++;
}

// with pull-up and pull-down in turn: follows both = floating (not wired);
// high against our pull-down = the ONU's pull-up (wired, released); low against pull-up = pressed
static void probeLine() {
  if (!pinOk()) {
    lineState = "off";
    return;
  }
  if (lastPin != cfg.btnPin) releasePin();
#ifdef ESP8266
  // no pull-downs on this chip: a released button and a missing wire both read high
  pinMode(cfg.btnPin, INPUT_PULLUP);
  delayMicroseconds(300);
  lineState = digitalRead(cfg.btnPin) == LOW ? "pressed" : "high";
  pinMode(cfg.btnPin, INPUT);
#else
  pinMode(cfg.btnPin, INPUT_PULLDOWN);
  delayMicroseconds(300);
  int lo = digitalRead(cfg.btnPin);
  pinMode(cfg.btnPin, INPUT_PULLUP);
  delayMicroseconds(300);
  int hi = digitalRead(cfg.btnPin);
  pinMode(cfg.btnPin, INPUT);
  if (lo == HIGH && hi == HIGH) lineState = "released";
  else if (lo == LOW && hi == LOW) lineState = "pressed";
  else lineState = "unwired";
#endif
}

namespace Hw {

void begin() {
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, HIGH);  // off (active low)
  releasePin();
}

void loop() {
  if (pressing && releaseAt && (int32_t)(millis() - releaseAt) >= 0) releasePin();
  if (!pressing && millis() - lastProbe > 150) {  // often enough to see somebody tap the button
    lastProbe = millis();
    probeLine();
    if (strcmp(lineState, "pressed")) handSince = 0;
    else if (!handSince) handSince = millis() | 1;
  }

  // blue LED: off when idle, flickers on ONU traffic like a USB stick, solid while pressing the
  // button, slow blink while the setup access point is up (no Wi-Fi configured / reachable)
  bool on = false;
  if (pressing) on = true;
  else if (cfg.actLed && millis() - Console::activityAt() < 120) on = (millis() / 45) % 2;
  else if (!WifiMgr::staConnected() && WifiMgr::apActive()) on = (millis() % 1000) < 120;
  digitalWrite(LED_PIN, on ? LOW : HIGH);
}

bool press(uint32_t ms, String* why) {
  if (!pinOk()) {
    if (why) *why = "button gpio not set (Setup)";
    return false;
  }
  if (ms < 50) ms = 50;
  if (ms > 30000) ms = 30000;
  pressPin();
  releaseAt = millis() + ms;
  return true;
}

void down() {
  if (!pinOk()) return;
  pressPin();
  releaseAt = millis() + 15000;  // safety: never stays pressed if the page goes away
}

void up() { releasePin(); }

uint32_t heldByHand() { return handSince && !pressing ? millis() - handSince + 1 : 0; }

String buttonJson() {
  String s = "{\"pin\":";
  s += cfg.btnPin;
  s += ",\"pressing\":";
  s += pressing ? "true" : "false";
  s += ",\"line\":\"";
  s += pressing ? "held by esp" : lineState;
  s += "\",\"left\":";
  s += pressing && releaseAt ? (long)(releaseAt - millis()) : 0L;
  s += ",\"presses\":";
  s += presses;
  s += "}";
  return s;
}

}  // namespace Hw
