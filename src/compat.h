#pragma once
// Everything that differs between the two supported chips:
//   ESP32-C3 (Super Mini)  - the original target, FreeRTOS, ~250 KB of heap
//   ESP8266  (NodeMCU)     - no RTOS, ~40 KB of heap, one full UART on fixed pins, no NVS
// The ESP8266 has no tasks: the console code runs from loop(), and every vTaskDelay() in it
// also runs `compatPump` so Wi-Fi, LED and the reset button stay alive during a job.
#include <Arduino.h>
#include <LittleFS.h>
#include <vector>

#ifdef ESP8266

#include <Updater.h>
#include <deque>
#include <map>

#define BOARD_NAME "esp8266"
#define FW_BIN_PATH ".pio/build/nodemcuv2/firmware.bin"

// UART0 belongs to the ONU, so there is no port left for a debug log.
struct NullLog : public Print {
  size_t write(uint8_t) override { return 1; }
  size_t write(const uint8_t*, size_t n) override { return n; }
};
extern NullLog Dbg;

// ---- the few FreeRTOS calls the console and XMODEM code use, single threaded.
// Network callbacks only run while loop() code yields, so none of this needs locking.
typedef int BaseType_t;
typedef unsigned UBaseType_t;
#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY 0xffffffffUL
#define pdMS_TO_TICKS(ms) (ms)

extern void (*compatPump)();
void vTaskDelay(uint32_t ms);  // only from loop() code, never from a network callback

struct CompatQueue {  // queue of pointers
  std::deque<void*> q;
  size_t cap;
};
typedef CompatQueue* QueueHandle_t;
QueueHandle_t xQueueCreate(size_t cap, size_t itemSize);
BaseType_t xQueueSend(QueueHandle_t q, const void* item, uint32_t wait);
BaseType_t xQueueSendToFront(QueueHandle_t q, const void* item, uint32_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void* item, uint32_t wait);
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q);

struct CompatStream {  // byte ring buffer
  uint8_t* buf;
  size_t cap, head, len;
};
typedef CompatStream* StreamBufferHandle_t;
StreamBufferHandle_t xStreamBufferCreate(size_t cap, size_t trigger);  // nullptr if out of memory
void vStreamBufferDelete(StreamBufferHandle_t s);
void xStreamBufferReset(StreamBufferHandle_t s);
size_t xStreamBufferSend(StreamBufferHandle_t s, const void* data, size_t n, uint32_t wait);
size_t xStreamBufferReceive(StreamBufferHandle_t s, void* data, size_t n, uint32_t wait);

typedef bool* SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex();
BaseType_t xSemaphoreTake(SemaphoreHandle_t m, uint32_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t m);

struct Mutex {
  void lock() {}
  void unlock() {}
};

// NVS replacement with the same calls: one small text file per namespace in LittleFS.
// OTA and USB uploads leave the filesystem alone, so settings survive updates here too.
class Preferences {
 public:
  bool begin(const char* ns, bool readOnly);
  void end();
  void clear();
  String getString(const char* k, const String& def);
  uint32_t getUInt(const char* k, uint32_t def);
  int getInt(const char* k, int def);
  bool getBool(const char* k, bool def);
  void putString(const char* k, const String& v);
  void putUInt(const char* k, uint32_t v);
  void putInt(const char* k, int v);
  void putBool(const char* k, bool v);

 private:
  std::map<String, String> kv;
  String path;
  bool dirty = false, ro = true;
};

#else  // ESP32

#include <Preferences.h>
#include <Update.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/stream_buffer.h>
#include <mutex>

#define BOARD_NAME "esp32c3"
#define FW_BIN_PATH ".pio/build/esp32c3/firmware.bin"
#define Dbg Serial
typedef std::mutex Mutex;

#endif

struct Lock {  // held for the enclosing scope
  Mutex& m;
  explicit Lock(Mutex& mx) : m(mx) { m.lock(); }
  ~Lock() { m.unlock(); }
  Lock(const Lock&) = delete;
};

// ---- same call on both chips
String resetReason();                            // why the chip started; a crash comes with its address
size_t maxAllocHeap();                          // largest block malloc could return
size_t fsTotal();
size_t fsUsed();
std::vector<String> listFiles(const char* dir);  // names only, no path
String sha256hex(const String& in);
uint32_t randomWord();
