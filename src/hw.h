#pragma once
#include <Arduino.h>

// Board extras: the ONU's reset button (wired to a GPIO) and the blue activity LED.
//
// ONU reset button: one pad is the ONU's GPIO, pulled up to 3.3 V; the other is ground.
// Wire ESP GPIO (default 5) -> the 3.3 V pad, ESP GND -> ONU GND (already shared by the UART).
// The ESP only ever pulls the line LOW (open drain) or lets it float, never drives it high,
// so the physical button keeps working and nothing fights.
namespace Hw {
void begin();
void loop();
// press the button for ms milliseconds (max 30 s). OpenWrt: < 1 s = reboot, >= 5 s = factory reset
bool press(uint32_t ms, String* why);
void down();     // hold until up() (auto-release after 15 s)
void up();
uint32_t heldByHand();  // ms the ONU's own button has been down, 0 = not pressed (or pressed by us)
String buttonJson();
}  // namespace Hw
