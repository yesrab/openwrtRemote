#include "upgrade.h"
#include "compat.h"
#include "console.h"
#include "oled.h"
#include "util.h"

namespace Upgrade {

const char* const IMAGE = "/tmp/owr-fw.bin";

static const uint32_t MAX_MS = 15 * 60000UL;
static volatile bool running = false;
static const char* volatile ph = "";
static bool keep = true;
static String failure;
static uint32_t startedAt = 0, endedAt = 0;

// the last console output, shown in the web page
static char logBuf[1200];
static size_t logLen = 0;
static Mutex logMx;
static void logLine(const char* s) {
  Lock l(logMx);
  size_t n = strlen(s);
  if (n > 200) n = 200;
  while (logLen + n + 2 > sizeof(logBuf)) {  // drop the oldest line
    char* nl = (char*)memchr(logBuf, '\n', logLen);
    size_t cut = nl ? nl - logBuf + 1 : logLen;
    memmove(logBuf, logBuf + cut, logLen - cut);
    logLen -= cut;
  }
  memcpy(logBuf + logLen, s, n);
  logLen += n;
  logBuf[logLen++] = '\n';
}

// one line of console output (or an unfinished one). Returns true when there is nothing left to wait for.
static bool look(const char* s, Job* job) {
  static const char mark[] = "@@UP ";
  const char* m = strstr(s, mark);
  if (m && m[5] >= '1' && m[5] <= '9' && !strcmp(ph, "starting")) {  // the echoed command has "$?" there
    job->err = "sysupgrade refused the image, nothing was written";
    return true;
  }
  if (strstr(s, "Commencing upgrade")) ph = "writing";
  if (!strcmp(ph, "starting")) return false;
  if (strstr(s, "Upgrade completed") || strstr(s, "ebooting system")) ph = "restarting";
  if (strstr(s, "U-Boot") || strstr(s, "Starting kernel") || strstr(s, "Linux version")) ph = "booting";
  return !strcmp(ph, "booting") && strstr(s, "ress Enter to activate");
}

static void run(HardwareSerial& U, Job* job) {
  char line[256];
  size_t n = 0;
  uint32_t t0 = millis();

  // a shell must answer before anything is typed
  while (U.read() >= 0) {}
  U.write(0x15);  // ^U: drop a half-typed line
  U.print("echo __OWR_U$((1))P__\r");
  bool shell = false;
  while (!shell && millis() - t0 < 5000) {
    int c = U.read();
    if (c < 0) {
      vTaskDelay(1);
      continue;
    }
    if (n < sizeof(line) - 1) line[n++] = (char)c;
    line[n] = 0;
    if (c == '\n') n = 0;
    shell = strstr(line, "__OWR_U1P__") != nullptr;
  }
  if (!shell) {
    job->err = "no shell on the console, nothing was started";
    return;
  }

  U.print(String("sysupgrade ") + (keep ? "" : "-n ") + IMAGE + "; echo \"@@UP $?\"\r");
  n = 0;
  int burst = 0;
  t0 = millis();
  for (;;) {
    if (!strcmp(ph, "starting") && millis() - t0 > 120000) {
      job->err = "sysupgrade did not start within 2 minutes, look at the terminal";
      return;
    }
    if (millis() - t0 > MAX_MS) {
      job->err = "the ONU did not come back within 15 minutes, look at the terminal";
      return;
    }
    int c = U.read();
    if (c < 0 || ++burst > 256) {
      burst = 0;
      vTaskDelay(1);
      if (c < 0) continue;
    }
    if (c == '\r' || c == 0) continue;
    if (c != '\n' && n < sizeof(line) - 1) {
      line[n++] = c < 32 || c > 126 ? '.' : (char)c;
      continue;
    }
    line[n] = 0;
    if (n) logLine(line);
    bool end = n && look(line, job);
    n = 0;
    if (c != '\n') line[n++] = c < 32 || c > 126 ? '.' : (char)c;  // it was a long line, not its end
    if (end) return;
  }
}

bool start(bool keepSettings, String* why) {
  if (running) {
    if (why) *why = "an upgrade is already running";
    return false;
  }
  keep = keepSettings;
  failure = "";
  {
    Lock l(logMx);
    logLen = 0;
  }
  ph = "starting";
  startedAt = millis();
  running = true;
  auto* j = new Job();
  j->raw = [j](HardwareSerial& U) {
    run(U, j);
    if (!j->err.length()) vTaskDelay(pdMS_TO_TICKS(3000));  // let init finish printing
  };
  j->done = [](Job* job) {
    failure = job->err;
    ph = job->err.length() ? "failed" : "done";
    endedAt = millis();
    running = false;
    if (failure.length()) Oled::web("Failed", "ONU upgrade", 'x');
    else Oled::web("Upgraded", "the ONU runs  the new system");
  };
  if (!Console::submit(j, why)) {
    delete j;
    ph = "";
    running = false;
    return false;
  }
  return true;
}

bool active() { return running; }
const char* phase() { return ph; }

String json() {
  String s = "{\"ok\":true,\"active\":";
  s += running ? "true" : "false";
  s += ",\"phase\":\"";
  s += ph;
  s += "\",\"seconds\":";
  s += startedAt ? ((running ? millis() : endedAt) - startedAt) / 1000 : 0UL;
  s += ",\"err\":\"" + jsonEscape(failure) + "\",\"log\":\"";
  String l;
  {
    Lock g(logMx);
    l.concat(logBuf, logLen);
  }
  s += jsonEscape(l);
  s += "\"}";
  return s;
}

}  // namespace Upgrade
