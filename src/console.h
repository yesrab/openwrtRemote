#pragma once
#include <Arduino.h>
#include <functional>
#include <vector>

// A command to run in the ONU's shell over the serial console.
// Jobs run one at a time on the console task; `done` is called later from loop().
struct Job {
  String cmd;                      // shell command (one line, <= ~450 chars)
  std::vector<String> pre;         // raw lines typed before the command (e.g. upload chunks)
  uint32_t timeoutMs = 15000;
  bool background = false;         // polling job: refused while someone is typing in the terminal
  bool urgent = false;             // goes to the front of the queue (page loads before polls)
  bool usesHelper = false;         // command needs /tmp/owr.sh (retried once after re-deploying it)
#ifdef ESP8266
  size_t maxOut = 7 * 1024;
#else
  size_t maxOut = 24 * 1024;
#endif
  std::function<void(Job*)> prep;           // fills `pre` right before the job runs (saves RAM while queued)
  std::function<void(const String&)> sink;  // per-line output (runs on console task); else -> out
  std::function<void()> onRetry;            // reset sink state before a retry
  std::function<void(Job*)> done;           // runs on loop() task
  // raw job: gets the UART exclusively, no login/shell handling (XMODEM, U-Boot...)
  std::function<void(HardwareSerial&)> raw;

  // results
  bool ok = false;
  int exitCode = -1;
  bool truncated = false;
  String out;
  String err;
};

namespace Console {
void begin();
bool submit(Job* job, String* why = nullptr);
void loopTick();  // call from loop(): delivers finished jobs

// terminal bridge
void termInput(const uint8_t* data, size_t len);
void setTermOutput(std::function<void(const uint8_t*, size_t)> out, std::function<size_t()> clients);

String statusJson();
const char* stateName();  // "ready", "booting", "no response"...
const char* linkName();   // "alive", "silent", "unplugged"...
const char* boardName();  // OpenWrt board name, "" until the first login
uint32_t gaspTime();      // millis() of the last "power is failing" message, 0 = none

// maintenance / recovery: no automatic logins, no polling, the console is all yours
void setRawMode(bool on);
bool rawMode();
// stop the ONU in U-Boot: sends Ctrl-C as soon as the boot banner shows up
// (reboot=true first types "reboot" into the Linux shell). Turns raw mode on.
void catchUboot(bool reboot);
void cancelCatch();
bool helperB64();
// only from inside a raw job (console task): re-checks the RX line, true if something drives it
bool lineProbe();
// only from inside a raw job: press Enter on normal and swapped pins to find reversed TX/RX
String wiringDetect(bool allowFix);
// only from inside a raw job: swap RX/TX pins (saved)
void swapPins();
void forceRelogin();
// millis() of the last UART traffic or job activity (activity LED)
uint32_t activityAt();
bool jobRunning();
bool termUsed(uint32_t ms);  // someone typed in the web terminal within the last ms
// logged in, nothing queued or running, not booting, not in maintenance
bool idle();
// flash writes (erase) stall the CPU long enough to drop UART bytes: never write flash while a job
// is receiving. flashTry() succeeds only between jobs; jobs wait for flashEnd().
bool flashTry();
void flashEnd();
}  // namespace Console
