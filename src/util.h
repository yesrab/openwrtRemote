#pragma once
#include <Arduino.h>

String jsonEscape(const String& s);
String urlEncode(const String& s, bool keepSlash = false);
String hexEncode(const uint8_t* data, size_t len);
String b64Encode(const uint8_t* data, size_t len);
String shellQuote(const String& s);
uint32_t fnv1a(const String& s);

// Streaming decoders, fed one character at a time; invalid characters are skipped.
struct HexDecoder {
  int hi = -1;
  // returns -1 if no byte completed, else the byte
  int feed(char c);
};

struct B64Decoder {
  uint32_t acc = 0;
  int n = 0;
  bool done = false;
  // writes up to 3 bytes to out, returns count
  int feed(char c, uint8_t* out);
};
