#pragma once
#include <Arduino.h>

namespace WifiMgr {
void begin();
void loop();
bool apActive();
bool staConnected();
String apName();
String scanJson();   // starts a scan if none is running; {"running":true} or {"running":false,"nets":[...]}
String infoJson();
}  // namespace WifiMgr
