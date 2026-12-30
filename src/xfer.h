#pragma once
#include <ESPAsyncWebServer.h>

// XMODEM / XMODEM-1K / YMODEM sender. The browser streams the file over the
// /xws WebSocket with credit-based flow control, so files of any size can be sent
// (e.g. to U-Boot's loadx / loady, or lrzsz on Linux) without storing them on the ESP.
namespace Xfer {
void begin(AsyncWebServer& server);
bool active();
size_t credit();  // bytes the browser may send ahead of "consumed"
}
