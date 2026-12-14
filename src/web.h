#pragma once
class AsyncWebServerRequest;

namespace Web {
void begin();
void loop();
bool authed(AsyncWebServerRequest* r);  // login cookie or basic auth (always true with no password)
}
