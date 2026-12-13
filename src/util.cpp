#include "util.h"

String jsonEscape(const String& s) {
  String o;
  o.reserve(s.length() + 16);
  for (size_t i = 0; i < s.length(); i++) {
    uint8_t c = (uint8_t)s[i];
    switch (c) {
      case '"':  o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20 || c == 0x7f) {
          char b[8];
          snprintf(b, sizeof(b), "\\u%04x", c);
          o += b;
        } else {
          o += (char)c;
        }
    }
  }
  return o;
}

String urlEncode(const String& s, bool keepSlash) {
  static const char* hex = "0123456789ABCDEF";
  String o;
  o.reserve(s.length() * 2);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~' ||
        (keepSlash && (c == '/' || c == ':' || c == '@' || c == '!' || c == '$' || c == '&' ||
                       c == '\'' || c == '(' || c == ')' || c == '*' || c == '+' || c == ',' ||
                       c == ';' || c == '='))) {
      o += c;
    } else {
      o += '%';
      o += hex[((uint8_t)c) >> 4];
      o += hex[((uint8_t)c) & 15];
    }
  }
  return o;
}

String hexEncode(const uint8_t* data, size_t len) {
  static const char* hex = "0123456789abcdef";
  String o;
  o.reserve(len * 2);
  for (size_t i = 0; i < len; i++) {
    o += hex[data[i] >> 4];
    o += hex[data[i] & 15];
  }
  return o;
}

String b64Encode(const uint8_t* d, size_t len) {
  static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  String o;
  o.reserve((len + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < len; i += 3) {
    uint32_t v = (d[i] << 16) | (d[i + 1] << 8) | d[i + 2];
    o += t[v >> 18]; o += t[(v >> 12) & 63]; o += t[(v >> 6) & 63]; o += t[v & 63];
  }
  if (i < len) {
    uint32_t v = d[i] << 16;
    if (i + 1 < len) v |= d[i + 1] << 8;
    o += t[v >> 18]; o += t[(v >> 12) & 63];
    o += (i + 1 < len) ? t[(v >> 6) & 63] : '=';
    o += '=';
  }
  return o;
}

String shellQuote(const String& s) {
  String o = "'";
  for (size_t i = 0; i < s.length(); i++) {
    if (s[i] == '\'') o += "'\\''";
    else o += s[i];
  }
  return o + "'";
}

uint32_t fnv1a(const String& s) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < s.length(); i++) {
    h ^= (uint8_t)s[i];
    h *= 16777619u;
  }
  return h;
}

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

int HexDecoder::feed(char c) {
  int v = hexVal(c);
  if (v < 0) return -1;
  if (hi < 0) { hi = v; return -1; }
  int b = (hi << 4) | v;
  hi = -1;
  return b;
}

static int b64Val(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

int B64Decoder::feed(char c, uint8_t* out) {
  if (done) return 0;
  if (c == '=') {
    // padding: flush what we have
    done = true;
    if (n == 2) { out[0] = (acc >> 4) & 0xff; n = 0; return 1; }
    if (n == 3) { out[0] = (acc >> 10) & 0xff; out[1] = (acc >> 2) & 0xff; n = 0; return 2; }
    n = 0;
    return 0;
  }
  int v = b64Val(c);
  if (v < 0) return 0;
  acc = (acc << 6) | v;
  if (++n == 4) {
    out[0] = (acc >> 16) & 0xff;
    out[1] = (acc >> 8) & 0xff;
    out[2] = acc & 0xff;
    n = 0;
    acc = 0;
    return 3;
  }
  return 0;
}
