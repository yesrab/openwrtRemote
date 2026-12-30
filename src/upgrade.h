#pragma once
#include <Arduino.h>

// Runs sysupgrade on the ONU with an image that already is in /tmp, and follows the console until
// the new system is up. Owns the UART meanwhile and types nothing once flash is being written:
// a stray key could stop U-Boot's countdown.
namespace Upgrade {
extern const char* const IMAGE;
bool start(bool keepSettings, String* why);
bool active();
const char* phase();  // "", starting, writing, restarting, booting, done, failed
String json();
}  // namespace Upgrade
