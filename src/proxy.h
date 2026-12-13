#pragma once
#include <ESPAsyncWebServer.h>

// Tunnels LuCI (uhttpd on the ONU) through the serial console:
// the request is typed in as hex, the ONU fetches it with nc from 127.0.0.1:80,
// gzips the response and prints it back as base64 (ucode) or hex (hexdump).
namespace Proxy {
void begin();
bool isProxyPath(const String& url);
void handle(AsyncWebServerRequest* request);
void bodyChunk(AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total);
void clearCache();
// fetch every /www/luci-static file into one flash pack (one console pass)
bool preload(String* why);
void loop();
// download a file from the ONU (gzip over the console, served as an attachment)
void pull(AsyncWebServerRequest* request, const String& path);
String statsJson();
}  // namespace Proxy
