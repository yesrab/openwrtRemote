#include "hw.h"
#include "console.h"
#include "settings.h"
#include "wifi_mgr.h"

static volatile bool pressing = false;
static uint32_t releaseAt = 0;
static uint32_t lastProbe = 0;
static const char* lineState = "unknown";  // released / pressed / unwired / off
static uint32_t presses = 0;

static bool pinOk() { return cfg.btnPin >= 0 && cfg.btnPin <= 21 && cfg.btnPin != cfg.rxPin && cfg.btnPin != cfg.txPin && cfg.btnPin != LED_PIN; }

static int lastPin = -1;

static void releasePin() {
  if (lastPin >= 0 && lastPin != cfg.btnPin) pinMode(lastPin, INPUT);  // pin changed in Setup: let go of the old one
  lastPin = pinOk() ? cfg.btnPin : -1;
  if (pinOk()) {
    if (cfg.btnFet) {  // transistor gate: actively held low (off); the gate pull-down covers boot
      pinMode(cfg.btnPin, OUTPUT);
      digitalWrite(cfg.btnPin, LOW);
    } else {
      pinMode(cfg.btnPin, INPUT);
    }
  }
  pressing = false;
  releaseAt = 0;
}

static void pressPin() {
  if (!pinOk()) return;
  if (cfg.btnFet) {
    pinMode(cfg.btnPin, OUTPUT);
    digitalWrite(cfg.btnPin, HIGH);  // gate on: the transistor shorts the two button pads
  } else {
    pinMode(cfg.btnPin, OUTPUT_OPEN_DRAIN);
    digitalWrite(cfg.btnPin, LOW);
  }
  pressing = true;
  presses++;
}

// with pull-up and pull-down in turn: follows both = floating (not wired);
// high against our pull-down = the ONU's pull-up (wired, released); low against pull-up = pressed
static void probeLine() {
  if (!pinOk()) {
    lineState = "off";
    return;
  }
  if (cfg.btnFet) {  // the gpio drives a gate: the button line itself can't be seen
    lineState = "transistor";
    if (lastPin != cfg.btnPin) releasePin();
    return;
  }
  if (lastPin != cfg.btnPin) releasePin();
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
}

namespace Hw {

void begin() {
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, HIGH);  // off (active low)
  releasePin();
}

void loop() {
  if (pressing && releaseAt && (int32_t)(millis() - releaseAt) >= 0) releasePin();
  if (!pressing && millis() - lastProbe > 2000) {
    lastProbe = millis();
    probeLine();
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
