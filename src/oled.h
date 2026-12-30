#pragma once
#include <Arduino.h>

// Optional 128x64 I2C status display: SH1106 (most 1.3" modules) or SSD1306 (most 0.96" ones).
// Found by itself at 0x3C / 0x3D and may be plugged in later. Boot animation, then a slideshow
// (fibre, optical, trend, lan, onu, network, clock), or how to join the setup access point.
namespace Oled {
enum { OFF = 0, AUTO = 1, SH1106 = 2, SSD1306 = 3 };  // cfg.oled
void begin();  // probes and starts the boot animation
void ready();  // end of setup(): the console may be used from now on
void loop();
void next();                 // next page, or wake a display that is off at night
void updating(int pct);      // firmware upload progress, -1 = none
void setClock(uint32_t utc, int tzMin);  // from a browser: time (if NTP gave none) and UTC offset
// Something done in the web UI, shown for a few seconds. mark: 'v' done, 'x' failed, '!' attention,
// '*' busy; pct >= 0 draws a progress bar instead. What happens at the device itself (cables, fibre,
// reset button) has priority: meanwhile and shortly after, these are dropped. Any task may call them.
void web(const char* title, const String& a = "", char mark = 'v', int pct = -1);
void show(int scene);        // the web UI opened a tab about this page
String statusJson();
}  // namespace Oled
