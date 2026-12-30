#include "compat.h"

#ifdef ESP8266
#include <user_interface.h>

#include <bearssl/bearssl_hash.h>

NullLog Dbg;

void (*compatPump)() = nullptr;

void vTaskDelay(uint32_t ms) {
  static bool inPump = false;
  delay(ms);
  if (!compatPump || inPump) return;
  inPump = true;
  compatPump();
  inPump = false;
}

QueueHandle_t xQueueCreate(size_t cap, size_t) {
  auto* q = new CompatQueue();
  q->cap = cap;
  return q;
}
BaseType_t xQueueSend(QueueHandle_t q, const void* item, uint32_t) {
  if (q->q.size() >= q->cap) return pdFALSE;
  q->q.push_back(*(void* const*)item);
  return pdTRUE;
}
BaseType_t xQueueSendToFront(QueueHandle_t q, const void* item, uint32_t) {
  if (q->q.size() >= q->cap) return pdFALSE;
  q->q.push_front(*(void* const*)item);
  return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t q, void* item, uint32_t) {
  if (q->q.empty()) return pdFALSE;
  *(void**)item = q->q.front();
  q->q.pop_front();
  return pdTRUE;
}
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) { return q->q.size(); }

StreamBufferHandle_t xStreamBufferCreate(size_t cap, size_t) {
  uint8_t* b = (uint8_t*)malloc(cap);
  if (!b) return nullptr;
  return new CompatStream{b, cap, 0, 0};
}
void vStreamBufferDelete(StreamBufferHandle_t s) {
  if (!s) return;
  free(s->buf);
  delete s;
}
void xStreamBufferReset(StreamBufferHandle_t s) { s->head = s->len = 0; }
size_t xStreamBufferSend(StreamBufferHandle_t s, const void* data, size_t n, uint32_t) {
  const uint8_t* p = (const uint8_t*)data;
  size_t put = 0;
  while (put < n && s->len < s->cap) {
    s->buf[(s->head + s->len) % s->cap] = p[put++];
    s->len++;
  }
  return put;
}
size_t xStreamBufferReceive(StreamBufferHandle_t s, void* data, size_t n, uint32_t wait) {
  uint32_t t = millis();
  while (!s->len) {
    if (millis() - t >= wait) return 0;
    vTaskDelay(1);
  }
  uint8_t* p = (uint8_t*)data;
  size_t got = 0;
  while (got < n && s->len) {
    p[got++] = s->buf[s->head];
    s->head = (s->head + 1) % s->cap;
    s->len--;
  }
  return got;
}

SemaphoreHandle_t xSemaphoreCreateMutex() { return new bool(false); }
BaseType_t xSemaphoreTake(SemaphoreHandle_t m, uint32_t wait) {
  uint32_t t = millis();
  while (*m) {
    if (millis() - t >= wait) return pdFALSE;
    vTaskDelay(1);
  }
  *m = true;
  return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t m) {
  *m = false;
  return pdTRUE;
}

// ---- Preferences: "key=value" lines, with \ and newlines escaped

bool Preferences::begin(const char* ns, bool readOnly) {
  LittleFS.begin();  // formats on first use; no-op when already mounted
  path = String("/nvs.") + ns;
  ro = readOnly;
  dirty = false;
  kv.clear();
  File f = LittleFS.open(path, "r");
  if (!f) return false;
  String k, v;
  bool inVal = false, escd = false;
  while (f.available()) {
    char c = (char)f.read();
    if (c == '\n') {
      if (inVal) kv[k] = v;
      k = "";
      v = "";
      inVal = escd = false;
    } else if (!inVal) {
      if (c == '=') inVal = true;
      else k += c;
    } else if (escd) {
      v += c == 'n' ? '\n' : c;
      escd = false;
    } else if (c == '\\') {
      escd = true;
    } else {
      v += c;
    }
  }
  f.close();
  return true;
}

void Preferences::end() {
  if (dirty && !ro) {
    // write aside, then rename: a power cut never leaves half a settings file
    String part = path + ".p";
    File f = LittleFS.open(part, "w");
    bool ok = (bool)f;
    for (auto& e : kv) {
      if (!ok) break;
      String l = e.first + "=";
      for (size_t i = 0; i < e.second.length(); i++) {
        char c = e.second[i];
        if (c == '\\') l += "\\\\";
        else if (c == '\n') l += "\\n";
        else l += c;
      }
      l += '\n';
      ok = f.write((const uint8_t*)l.c_str(), l.length()) == l.length();
    }
    if (f) f.close();
    if (ok) LittleFS.rename(part, path);
    else LittleFS.remove(part);
  }
  dirty = false;
  kv.clear();
}

void Preferences::clear() {
  kv.clear();
  dirty = true;
}
String Preferences::getString(const char* k, const String& def) {
  auto it = kv.find(k);
  return it == kv.end() ? def : it->second;
}
uint32_t Preferences::getUInt(const char* k, uint32_t def) {
  auto it = kv.find(k);
  return it == kv.end() ? def : strtoul(it->second.c_str(), nullptr, 10);
}
int Preferences::getInt(const char* k, int def) {
  auto it = kv.find(k);
  return it == kv.end() ? def : it->second.toInt();
}
bool Preferences::getBool(const char* k, bool def) { return getInt(k, def ? 1 : 0) != 0; }
void Preferences::putString(const char* k, const String& v) {
  auto it = kv.find(k);
  if (it != kv.end() && it->second == v) return;
  kv[k] = v;
  dirty = true;
}
void Preferences::putUInt(const char* k, uint32_t v) { putString(k, String(v)); }
void Preferences::putInt(const char* k, int v) { putString(k, String(v)); }
void Preferences::putBool(const char* k, bool v) { putString(k, v ? "1" : "0"); }

String resetReason() {
  uint32_t r = ESP.getResetInfoPtr()->reason;  // the long text only helps after a crash or a watchdog
  return r >= REASON_WDT_RST && r <= REASON_SOFT_WDT_RST ? ESP.getResetInfo() : ESP.getResetReason();
}
size_t maxAllocHeap() { return ESP.getMaxFreeBlockSize(); }
size_t fsTotal() {
  FSInfo i;
  return LittleFS.info(i) ? i.totalBytes : 0;
}
size_t fsUsed() {
  FSInfo i;
  return LittleFS.info(i) ? i.usedBytes : 0;
}

std::vector<String> listFiles(const char* dir) {
  std::vector<String> names;
  Dir d = LittleFS.openDir(dir);
  while (d.next()) names.push_back(d.fileName());
  return names;
}

String sha256hex(const String& in) {
  uint8_t h[32];
  br_sha256_context c;
  br_sha256_init(&c);
  br_sha256_update(&c, in.c_str(), in.length());
  br_sha256_out(&c, h);
  String o;
  o.reserve(64);
  for (uint8_t b : h) {
    o += "0123456789abcdef"[b >> 4];
    o += "0123456789abcdef"[b & 15];
  }
  return o;
}

uint32_t randomWord() { return ESP.random(); }

#else  // ESP32

#include <SHA2Builder.h>

String resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "restarted by software";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "supply voltage too low";
    default: return "reset " + String((int)esp_reset_reason());
  }
}
size_t maxAllocHeap() { return ESP.getMaxAllocHeap(); }
size_t fsTotal() { return LittleFS.totalBytes(); }
size_t fsUsed() { return LittleFS.usedBytes(); }

std::vector<String> listFiles(const char* dir) {
  std::vector<String> names;
  File d = LittleFS.open(dir);
  if (!d) return names;
  for (File f = d.openNextFile(); f; f = d.openNextFile()) names.push_back(f.name());
  d.close();
  return names;
}

String sha256hex(const String& in) {
  SHA256Builder b;
  b.begin();
  b.add((const uint8_t*)in.c_str(), in.length());
  b.calculate();
  return b.toString();
}

uint32_t randomWord() { return esp_random(); }

#endif
