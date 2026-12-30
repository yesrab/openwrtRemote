#include "proxy.h"
#include "console.h"
#include "settings.h"
#include "util.h"
#include "compat.h"
#include <map>
#include <memory>
#include <string>

#ifdef ESP8266
static const size_t MAX_BODY = 4 * 1024;
static const size_t MEM_BODY = 6 * 1024;        // bigger responses are streamed to flash
static const size_t MEM_HEADROOM = 8 * 1024;
static const size_t MAX_PENDING = 8 * 1024;
#else
static const size_t MAX_BODY = 24 * 1024;
static const size_t MEM_BODY = 60 * 1024;
static const size_t MEM_HEADROOM = 24 * 1024;
static const size_t MAX_PENDING = 96 * 1024;
#endif
static const int TMP_SLOTS = 12;
static int tmpSlot = 0;
static uint32_t hits = 0, misses = 0, fetched = 0, errors = 0;

// ---- LuCI static pack: every /www/luci-static file in one flash file + an index.
// One pass over the console (~1 min) instead of ~1 s per file, and no 4 KB block per small file.
struct PackEnt {
  uint32_t off, len;
};
static std::map<String, PackEnt> packIdx;  // "/luci-static/..." -> slice of /c/pack
static uint32_t packBytes = 0;
static Mutex packMx;
static String luciVer;                     // ?v= of LuCI's asset URLs; a change clears the cache
static volatile bool warming = false;
static volatile uint32_t warmFiles = 0;
static String warmErr;
#ifndef ESP8266
static uint32_t warmLast = 0, idleSince = 0;
static int warmFails = 0;
#endif

static String ctypeFor(const String& path) {
  String p = path;
  p.toLowerCase();
  if (p.endsWith(".js")) return "application/javascript";
  if (p.endsWith(".css")) return "text/css";
  if (p.endsWith(".svg")) return "image/svg+xml";
  if (p.endsWith(".png")) return "image/png";
  if (p.endsWith(".webp")) return "image/webp";
  if (p.endsWith(".gif")) return "image/gif";
  if (p.endsWith(".jpg") || p.endsWith(".jpeg")) return "image/jpeg";
  if (p.endsWith(".ico")) return "image/x-icon";
  if (p.endsWith(".woff2")) return "font/woff2";
  if (p.endsWith(".woff")) return "font/woff";
  if (p.endsWith(".json")) return "application/json";
  if (p.endsWith(".html") || p.endsWith(".htm")) return "text/html";
  if (p.endsWith(".txt")) return "text/plain";
  return "application/octet-stream";
}

static String fileCachePath(const String& url) {
  char hb[16];
  snprintf(hb, sizeof(hb), "%08lx", (unsigned long)fnv1a(url));
  return String("/c/") + hb;
}

// per-file cache entries only (pack, index and version stay)
static void clearFiles() {
  for (auto& n : listFiles("/c"))
    if (n.length() == 8 && n != "pack.idx") LittleFS.remove(String("/c/") + n);
}

static void loadPack() {
  Lock lk(packMx);
  packIdx.clear();
  packBytes = 0;
  if (!LittleFS.exists("/c/pack")) return;
  File f = LittleFS.open("/c/pack.idx", "r");
  if (!f) return;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    int a = line.indexOf(' '), b = line.indexOf(' ', a + 1);
    if (a < 0 || b < 0) continue;
    PackEnt e{(uint32_t)line.substring(0, a).toInt(), (uint32_t)line.substring(a + 1, b).toInt()};
    packIdx[line.substring(b + 1)] = e;
    packBytes += e.len;
  }
  f.close();
}

#ifndef ESP8266  // no preload there: a batch and the 88-file index don't fit in its RAM
// one batch of the preload: ~20 KB of gzip, kept in RAM, written to flash after the job
struct WarmBatch {
  int mode = 0;
  bool done = false, ended = false;
  int next = -1;
  uint32_t expect = 0;
  String cur, err;
  std::shared_ptr<std::string> data;
  std::vector<std::pair<String, std::shared_ptr<std::string>>> files;
  B64Decoder b64;
  HexDecoder hex;

  void reset() {
    mode = 0;
    done = ended = false;
    next = -1;
    cur = err = "";
    data.reset();
    files.clear();
  }
  void endFile() {
    if (data && data->size() == expect) files.push_back({cur, data});
    data.reset();
    cur = "";
  }
  void onLine(const String& line) {
    if (line.startsWith("@@ERR ")) {
      err = line.substring(6);
      return;
    }
    if (line.startsWith("@@M ")) {
      reset();
      mode = line.endsWith("b64") ? 1 : 2;
      return;
    }
    if (!mode) return;
    if (line.startsWith("@@F ")) {
      endFile();
      String r = line.substring(4);
      int sp = r.indexOf(' ');
      expect = r.substring(0, sp).toInt();
      cur = "/luci-static/" + r.substring(sp + 1);
      data = std::make_shared<std::string>();
      data->reserve(expect);
      b64 = B64Decoder();
      hex = HexDecoder();
      warmFiles = warmFiles + 1;
      return;
    }
    if (line.startsWith("@@N ") || line.startsWith("@@E")) {
      endFile();
      if (line.startsWith("@@N ")) next = line.substring(4).toInt();
      else ended = true;
      done = true;
      return;
    }
    if (!data) return;
    uint8_t out[3];
    for (size_t i = 0; i < line.length(); i++) {
      if (mode == 1) {
        int n = b64.feed(line[i], out);
        for (int k = 0; k < n; k++) data->push_back((char)out[k]);
      } else {
        int b = hex.feed(line[i]);
        if (b >= 0) data->push_back((char)b);
      }
    }
  }
};

// preload state machine (loop task): batch job -> write batch to /c/pack.p -> next batch ...
static struct {
  bool manual = false;
  int next = 0;
  bool last = false;
  bool needSubmit = false;
  bool ready = false;  // a batch finished and waits to be written
  uint32_t off = 0;
  uint32_t lastSubmit = 0;
  uint32_t waitSince = 0;  // first failed attempt to queue the next batch
  std::vector<std::pair<String, PackEnt>> ents;
  std::vector<std::pair<String, std::shared_ptr<std::string>>> pending;
} W;

static void warmFail(const String& why) {
  warming = false;
  W.needSubmit = false;
  W.pending.clear();
  W.ents.clear();
  warmLast = millis();
  warmErr = why;
  warmFails++;
  if (Console::flashTry()) {
    LittleFS.remove("/c/pack.p");
    Console::flashEnd();
  }
  Dbg.printf("[luci] preload failed: %s\n", why.c_str());
}

static bool submitBatch(String* why) {
  if (maxAllocHeap() < 32 * 1024) {  // each file is its own buffer: the largest is ~21 KB
    if (why) *why = "not enough free RAM right now";
    return false;
  }
  auto st = std::make_shared<WarmBatch>();
  auto* j = new Job();
  j->usesHelper = true;
  j->background = !W.manual;
  j->timeoutMs = 120000;
  j->cmd = "sh /tmp/owr.sh pack " + String(W.next) + " 20000";
  j->sink = [st](const String& line) { st->onLine(line); };
  j->onRetry = [st]() { st->reset(); };
  j->done = [st](Job* job) {
    if (!warming) return;
    if (!job->ok || !st->done) {
      warmFail(st->err.length() ? st->err : job->ok ? String("incomplete batch") : job->err);
      return;
    }
    for (auto& f : st->files) W.pending.push_back(f);
    W.last = st->ended;
    if (!st->ended) W.next = st->next;
    W.ready = true;
  };
  W.lastSubmit = millis();
  if (!Console::submit(j, why)) {
    delete j;
    return false;
  }
  W.needSubmit = false;
  return true;
}

static bool startWarm(bool manual, String* why) {
  if (warming) {
    if (why) *why = "already preloading";
    return false;
  }
  if (!Console::flashTry()) {
    if (why) *why = "console busy, try again in a moment";
    return false;
  }
  clearFiles();  // the pack replaces them, and the space is needed
  LittleFS.remove("/c/pack.p");
  Console::flashEnd();
  W.manual = manual;
  W.next = 0;
  W.last = false;
  W.off = 0;
  W.ents.clear();
  W.pending.clear();
  W.ready = false;
  W.needSubmit = false;
  W.waitSince = 0;
  warming = true;
  warmFiles = 0;
  if (!submitBatch(why)) {
    warming = false;
    return false;
  }
  return true;
}

// loop task: flush finished batches / cached files to flash while no job is receiving
static void warmLoop() {
  if (!warming) return;
  if (W.needSubmit && millis() - W.lastSubmit > 3000) {
    String why;
    if (submitBatch(&why)) {
      W.waitSince = 0;
    } else {
      if (!W.waitSince) W.waitSince = millis();
      if (millis() - W.waitSince > 120000) warmFail("could not continue: " + why);
      W.lastSubmit = millis();
    }
    return;
  }
  if (!W.ready || W.needSubmit) return;
  if (!Console::flashTry()) return;
  W.ready = false;
  bool ok = true;
  if (!W.pending.empty()) {
    File f = LittleFS.open("/c/pack.p", "a");
    ok = (bool)f;
    for (auto& e : W.pending) {
      if (!ok) break;
      size_t n = e.second->size();
      if (f.write((const uint8_t*)e.second->data(), n) != n) {
        ok = false;
        break;
      }
      W.ents.push_back({e.first, PackEnt{W.off, (uint32_t)n}});
      W.off += n;
    }
    if (f) f.close();
    W.pending.clear();
  }
  if (ok && W.last) {
    {
      Lock lk(packMx);
      packIdx.clear();
      LittleFS.remove("/c/pack");
      LittleFS.rename("/c/pack.p", "/c/pack");
      File ix = LittleFS.open("/c/pack.idx", "w");
      for (auto& e : W.ents)
        if (ix) ix.printf("%lu %lu %s\n", (unsigned long)e.second.off, (unsigned long)e.second.len, e.first.c_str());
      if (ix) ix.close();
    }
    Console::flashEnd();
    loadPack();
    warming = false;
    warmLast = millis();
    warmErr = "";
    warmFails = 0;
    Dbg.printf("[luci] preloaded %u files, %lu bytes\n", (unsigned)W.ents.size(), (unsigned long)packBytes);
    W.ents.clear();
    return;
  }
  Console::flashEnd();
  if (!ok) {
    warmFail("ESP flash full");
    return;
  }
  W.needSubmit = true;
  W.lastSubmit = 0;
}
#endif

struct ProxyState {
  std::string raw;   // complete HTTP request
  String url;
  bool cacheable = false;
  String cachePath;
  int tries = 0;
  bool pull = false;   // file download from the ONU instead of an HTTP fetch
  String errMsg;

  // parse state (console task)
  int mode = 0;      // 1 = b64, 2 = hex
  int section = 0;   // 1 = header, 2 = body
  size_t hdrExpect = 0, bodyExpect = 0, rawBodyLen = 0, bodyGot = 0;
  std::string header;
  std::shared_ptr<std::string> mem;  // body kept in RAM (no flash writes while receiving)
  String bodyPath;   // final path
  String partPath;   // being written
  File f;
  bool fileOk = false;
  bool complete = false;
  B64Decoder b64;
  HexDecoder hex;
  uint8_t wbuf[512];
  size_t wlen = 0;

  void reset() {
    mode = section = 0;
    hdrExpect = bodyExpect = rawBodyLen = bodyGot = 0;
    header.clear();
    if (f) f.close();
    fileOk = false;
    complete = false;
    mem.reset();
    b64 = B64Decoder();
    hex = HexDecoder();
    wlen = 0;
  }

  void flush() {
    if (wlen && f) {
      if (f.write(wbuf, wlen) != wlen) fileOk = false;
    }
    wlen = 0;
  }

  void put(uint8_t b) {
    if (section == 1) {
      header += (char)b;
    } else if (section == 2) {
      bodyGot++;
      if (mem) {
        mem->push_back((char)b);
        return;
      }
      wbuf[wlen++] = b;
      if (wlen == sizeof(wbuf)) flush();
    }
  }

  void decodeLine(const String& line) {
    uint8_t out[3];
    for (size_t i = 0; i < line.length(); i++) {
      char c = line[i];
      if (mode == 1) {
        int n = b64.feed(c, out);
        for (int k = 0; k < n; k++) put(out[k]);
      } else if (mode == 2) {
        int b = hex.feed(c);
        if (b >= 0) put((uint8_t)b);
      }
    }
  }

  int statusCode() const {
    // "HTTP/1.1 200 OK"
    size_t sp = header.find(' ');
    if (sp == std::string::npos) return 0;
    return atoi(header.c_str() + sp + 1);
  }

  void onLine(const String& line) {
    if (line.startsWith("@@ERR ")) {
      errMsg = line.substring(6);
      return;
    }
    if (line.startsWith("@@M ")) {
      reset();
      mode = line.endsWith("b64") ? 1 : 2;
      return;
    }
    if (!mode) return;
    if (line.startsWith("@@H ")) {
      section = 1;
      hdrExpect = line.substring(4).toInt();
      b64 = B64Decoder();
      hex = HexDecoder();
      return;
    }
    if (line.startsWith("@@B ")) {
      // "@@B <gz size> <raw size>"
      String rest = line.substring(4);
      rest.trim();
      int sp = rest.indexOf(' ');
      bodyExpect = rest.substring(0, sp).toInt();
      rawBodyLen = sp > 0 ? rest.substring(sp + 1).toInt() : 0;
      section = 2;
      b64 = B64Decoder();
      hex = HexDecoder();
      // small enough: keep it in RAM. Writing flash while the UART streams drops bytes.
      if (bodyExpect <= MEM_BODY && maxAllocHeap() > bodyExpect + MEM_HEADROOM) {
        mem = std::make_shared<std::string>();
        mem->reserve(bodyExpect);
        fileOk = true;
        return;
      }
      // too big for RAM: stream to flash (on the ESP32 a flash erase can still drop bytes; the fetch is retried)
      bodyPath = String("/t/") + tmpSlot;
      tmpSlot = (tmpSlot + 1) % TMP_SLOTS;
      partPath = bodyPath + ".p";
      LittleFS.remove(partPath);
      if (bodyExpect + 24 * 1024 > fsTotal() - fsUsed()) {
        errMsg = "too large for the ESP's flash (" + String((unsigned long)bodyExpect) + " bytes compressed)";
        fileOk = false;
        return;
      }
      f = LittleFS.open(partPath, "w");
      fileOk = (bool)f;
      return;
    }
    if (line.startsWith("@@E")) {
      flush();
      if (f) f.close();
      section = 0;
      complete = true;
      if (mem) {
        fileOk = bodyGot == bodyExpect && header.size() == hdrExpect;
        return;
      }
      if (fileOk && bodyGot == bodyExpect && header.size() == hdrExpect) {
        LittleFS.remove(bodyPath);
        LittleFS.rename(partPath, bodyPath);
      } else {
        LittleFS.remove(partPath);
        fileOk = false;
      }
      return;
    }
    if (section) decodeLine(line);
  }
};

static String errorPage(const String& title, const String& msg) {
  return "<!doctype html><meta name=viewport content='width=device-width'><body style='font-family:sans-serif;"
         "background:#11151c;color:#dde;padding:2em'><h2>" + title + "</h2><p>" + msg +
         "</p><p><a style='color:#6af' href='/'>Back to OpenWrt Remote</a></p>";
}

static void submitFetch(std::shared_ptr<ProxyState> st, AsyncWebServerRequestPtr reqPtr);

static AsyncWebServerResponse* memResponse(AsyncWebServerRequest* rq, const char* ctype,
                                           std::shared_ptr<std::string> m) {
  return rq->beginResponse(ctype, m->size(), [m](uint8_t* buf, size_t maxLen, size_t index) -> size_t {
    if (index >= m->size()) return 0;
    size_t n = std::min(m->size() - index, maxLen);
    memcpy(buf, m->data() + index, n);
    return n;
  });
}

// cache files waiting to be written to flash between console jobs
struct PendingWrite {
  String path;
  std::shared_ptr<std::string> data;
};
static std::vector<PendingWrite> pendingWrites;
static size_t pendingBytes = 0;

static void queueCacheWrite(const String& path, std::shared_ptr<std::string> data) {
  if (pendingBytes + data->size() > MAX_PENDING || pendingWrites.size() >= 16) return;  // skip, fetched again later
  pendingWrites.push_back({path, data});
  pendingBytes += data->size();
}

static bool writeFile(const String& path, const std::string& d) {
  String part = path + ".p";
  File f = LittleFS.open(part, "w");
  if (!f) return false;
  bool ok = f.write((const uint8_t*)d.data(), d.size()) == d.size();
  f.close();
  if (ok) {
    LittleFS.remove(path);
    ok = LittleFS.rename(part, path);
  }
  if (!ok) LittleFS.remove(part);
  return ok;
}

static void deliver(std::shared_ptr<ProxyState> st, AsyncWebServerRequestPtr reqPtr, Job* j) {
  auto rq = reqPtr.lock();
  if (!rq) {
    if (st->fileOk && !st->cacheable && !st->mem) LittleFS.remove(st->bodyPath);
    return;
  }
  if (!j->ok || !st->complete) {
    errors++;
    rq->send(502, "text/html", errorPage("LuCI via serial failed", "Console error: " + j->err));
    return;
  }
  if (!st->fileOk) {
    if (st->tries < 2) {  // transfer corrupted (stray console output?), try again
      submitFetch(st, reqPtr);
      return;
    }
    errors++;
    rq->send(502, "text/html", errorPage("LuCI via serial failed", "The response was corrupted in transit."));
    return;
  }
  fetched++;

  // parse the upstream header block
  const std::string& h = st->header;
  int code = st->statusCode();
  if (code <= 0) {
    errors++;
    rq->send(502, "text/html",
             errorPage("No answer from uhttpd", "Nothing came back from 127.0.0.1:80 on the ONU. Is uhttpd running?"));
    return;
  }
  String ctype = ctypeFor(st->url);  // static files read without uhttpd carry no type
  String location;
  std::vector<std::pair<String, String>> extra;
  size_t pos = h.find("\r\n");
  while (pos != std::string::npos && pos + 2 < h.size()) {
    size_t start = pos + 2;
    size_t end = h.find("\r\n", start);
    if (end == std::string::npos) end = h.size();
    if (end == start) break;
    size_t colon = h.find(':', start);
    if (colon != std::string::npos && colon < end) {
      String name = String(h.substr(start, colon - start).c_str());
      size_t vs = colon + 1;
      while (vs < end && h[vs] == ' ') vs++;
      String value = String(h.substr(vs, end - vs).c_str());
      String lname = name;
      lname.toLowerCase();
      if (lname == "content-type") ctype = value;
      else if (lname == "location") location = value;
      else if (lname != "content-length" && lname != "content-encoding" && lname != "transfer-encoding" &&
               lname != "connection" && lname != "keep-alive" && lname != "date" && lname != "server" &&
               lname != "x-frame-options")
        extra.push_back({name, value});
    }
    pos = end;
  }

  if (code >= 300 && code < 400 && location.startsWith("https://")) {
    rq->send(502, "text/html",
             errorPage("uhttpd redirects to HTTPS",
                       "The ONU's web server sends every plain HTTP request to HTTPS, which can't go through the "
                       "serial tunnel. Open <b>Tools &rarr; Disable HTTPS redirect</b> in OpenWrt Remote (runs "
                       "<code>uci set uhttpd.main.redirect_https=0</code>), then reload."));
    return;
  }

  AsyncWebServerResponse* resp;
  bool noBody = code == 204 || code == 304 || st->rawBodyLen == 0 || rq->method() == HTTP_HEAD;
  if (noBody) {
    resp = rq->beginResponse(code, ctype.c_str(), "");
  } else {
    if (st->mem) {
      resp = memResponse(rq.get(), ctype.c_str(), st->mem);
      if (st->cacheable && code == 200) queueCacheWrite(st->cachePath, st->mem);
    } else {
#ifdef ESP8266
      // already in flash: make it the cache entry (no job is receiving while loop() is here)
      if (st->cacheable && code == 200) {
        if (fsTotal() - fsUsed() < 120 * 1024) clearFiles();
        LittleFS.remove(st->cachePath);
        if (LittleFS.rename(st->bodyPath, st->cachePath)) st->bodyPath = st->cachePath;
      }
#endif
      resp = rq->beginResponse(LittleFS, st->bodyPath, ctype.c_str());
    }
    resp->setCode(code);
    resp->addHeader("Content-Encoding", "gzip");
  }
  if (location.length()) resp->addHeader("Location", location.c_str());
  for (auto& kv : extra) resp->addHeader(kv.first.c_str(), kv.second.c_str(), false);
  if (st->cacheable && code == 200) resp->addHeader("Cache-Control", "public, max-age=604800", true);
  rq->send(resp);
}

static void deliverPull(std::shared_ptr<ProxyState> st, AsyncWebServerRequestPtr reqPtr, Job* j) {
  auto rq = reqPtr.lock();
  if (!rq) {
    if (!st->mem) LittleFS.remove(st->bodyPath);
    return;
  }
  if (!j->ok || !st->complete || !st->fileOk) {
    String why = st->errMsg.length() ? st->errMsg : j->ok ? String("transfer corrupted") : j->err;
    rq->send(500, "text/plain", "Download failed: " + why);
    return;
  }
  String name = st->url;
  int slash = name.lastIndexOf('/');
  if (slash >= 0) name = name.substring(slash + 1);
  if (!name.length()) name = "download.bin";
  AsyncWebServerResponse* resp = st->mem ? memResponse(rq.get(), "application/octet-stream", st->mem)
                                         : rq->beginResponse(LittleFS, st->bodyPath, "application/octet-stream");
  resp->addHeader("Content-Encoding", "gzip");
  resp->addHeader("Content-Disposition", ("attachment; filename=\"" + name + "\"").c_str(), true);
  rq->send(resp);
}

static void submitFetch(std::shared_ptr<ProxyState> st, AsyncWebServerRequestPtr reqPtr) {
  st->tries++;
  st->reset();

  auto* j = new Job();
  j->usesHelper = true;
  j->timeoutMs = 180000;
  j->prep = [st](Job* job) {
    job->pre.clear();
    job->pre.push_back("mkdir -p /tmp/owr; rm -f /tmp/owr/q");
    for (size_t i = 0; i < st->raw.size(); i += 180)
      job->pre.push_back("echo -n " + hexEncode((const uint8_t*)st->raw.data() + i, std::min<size_t>(180, st->raw.size() - i)) +
                         ">>/tmp/owr/q");
  };
  j->cmd = "sh /tmp/owr.sh req";
  if (st->pull) {
    j->prep = nullptr;
    j->timeoutMs = 600000;
    j->cmd = "sh /tmp/owr.sh get " + shellQuote(st->url);
  }
  j->urgent = !st->pull && st->raw.compare(0, 4, "GET ") == 0;  // page loads before LuCI's polls
  j->sink = [st](const String& line) { st->onLine(line); };
  j->onRetry = [st]() { st->reset(); };
  j->done = [st, reqPtr](Job* job) {
    if (st->pull) deliverPull(st, reqPtr, job);
    else deliver(st, reqPtr, job);
  };

  String why;
  if (!Console::submit(j, &why)) {
    delete j;
    if (auto rq = reqPtr.lock()) rq->send(503, "text/plain", "OpenWrt Remote: " + why);
  }
}

static void cacheLoop() {
  if (pendingWrites.empty() || !Console::flashTry()) return;
  if (fsTotal() - fsUsed() < 120 * 1024) clearFiles();
  for (auto& w : pendingWrites) writeFile(w.path, *w.data);
  pendingWrites.clear();
  pendingBytes = 0;
  Console::flashEnd();
}

namespace Proxy {

void begin() {
  LittleFS.mkdir("/t");
  LittleFS.mkdir("/c");
  if (!LittleFS.exists("/c/k2")) {  // cache layout changed (keys without ?v=, no .m files)
    clearCache();
    File k = LittleFS.open("/c/k2", "w");
    if (k) k.close();
  }
  File v = LittleFS.open("/c/ver", "r");
  if (v) {
    luciVer = v.readString();
    v.close();
  }
  loadPack();
  // stale temp files from before the reboot
  for (auto& n : listFiles("/t")) LittleFS.remove(String("/t/") + n);
}

bool isProxyPath(const String& url) {
  return url.startsWith("/cgi-bin/") || url.startsWith("/luci-static/") || url == "/ubus" ||
         url.startsWith("/ubus/");
}

void bodyChunk(AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total) {
  if (total > MAX_BODY) return;
  if (index == 0) {
    if (request->_tempObject) free(request->_tempObject);
    request->_tempObject = malloc(total + 1);
  }
  if (request->_tempObject && index + len <= total) memcpy((uint8_t*)request->_tempObject + index, data, len);
}

void handle(AsyncWebServerRequest* rq) {
  String url = rq->url();
  bool isGet = rq->method() == HTTP_GET;

  // query string
  String q;
  for (size_t i = 0; i < rq->params(); i++) {
    const AsyncWebParameter* p = rq->getParam(i);
    if (p->isPost() || p->isFile()) continue;
    if (q.length()) q += '&';
    q += urlEncode(p->name()) + "=" + urlEncode(p->value());
  }
  String target = urlEncode(url, true);
  if (q.length()) target += "?" + q;

  // static LuCI assets: serve from flash (preloaded pack, then single cached files)
  bool cacheable = cfg.luciCache && isGet && url.startsWith("/luci-static/");
  String cachePath;
  if (cacheable) {
    // LuCI versions its asset URLs (?v=26.285.40306~d12d553-0): a new LuCI = drop the cache
    if (rq->hasParam("v")) {
      String v = rq->getParam("v")->value();
      int dash = v.indexOf('-');
      if (dash > 0) v = v.substring(0, dash);
      if (v.length() && v != luciVer) {
        if (luciVer.length()) clearCache();
        luciVer = v;
        File vf = LittleFS.open("/c/ver", "w");
        if (vf) {
          vf.print(v);
          vf.close();
        }
      }
    }
    String ctype = ctypeFor(url);
    PackEnt e{0, 0};
    bool inPack = false;
    {
      Lock lk(packMx);
      auto it = packIdx.find(url);
      if (it != packIdx.end()) {
        e = it->second;
        inPack = true;
      }
    }
    if (inPack) {
      auto fp = std::make_shared<File>(LittleFS.open("/c/pack", "r"));
      if (*fp) {
        uint32_t off = e.off, len = e.len;
        AsyncWebServerResponse* resp =
            rq->beginResponse(ctype.c_str(), len, [fp, off, len](uint8_t* buf, size_t maxLen, size_t index) -> size_t {
              if (index >= len) return 0;
              size_t n = std::min((size_t)(len - index), maxLen);
              if (!fp->seek(off + index)) return 0;
              return fp->read(buf, n);
            });
        resp->addHeader("Content-Encoding", "gzip");
        resp->addHeader("Cache-Control", "public, max-age=604800");
        rq->send(resp);
        hits++;
        return;
      }
    }
    cachePath = fileCachePath(url);
    if (LittleFS.exists(cachePath)) {
      AsyncWebServerResponse* resp = rq->beginResponse(LittleFS, cachePath, ctype.c_str());
      resp->addHeader("Content-Encoding", "gzip");
      resp->addHeader("Cache-Control", "public, max-age=604800");
      rq->send(resp);
      hits++;
      return;
    }
    misses++;
  }

#ifdef ESP8266
  if (maxAllocHeap() < 7 * 1024) {
    rq->send(503, "text/plain", "OpenWrt Remote: out of memory, too many requests at once");
    return;
  }
#endif

  // body
  std::string body;
  size_t clen = rq->contentLength();
  if (clen > MAX_BODY) {
    rq->send(413, "text/plain", "Request body too large for the serial tunnel (file uploads are not supported)");
    return;
  }
  if (rq->_tempObject && clen) {
    body.assign((const char*)rq->_tempObject, clen);
  } else if (rq->method() == HTTP_POST || rq->method() == HTTP_PUT) {
    // url-encoded forms were parsed into params by the server: rebuild them
    String b;
    for (size_t i = 0; i < rq->params(); i++) {
      const AsyncWebParameter* p = rq->getParam(i);
      if (!p->isPost() || p->isFile()) continue;
      if (b.length()) b += '&';
      b += urlEncode(p->name()) + "=" + urlEncode(p->value());
    }
    body = b.c_str();
  }

  auto st = std::make_shared<ProxyState>();
  st->url = url;
  st->cacheable = cacheable;
  st->cachePath = cachePath;
  std::string& r = st->raw;
  r.reserve(512 + body.size());
  r += rq->methodToString();
  r += ' ';
  r += target.c_str();
  r += " HTTP/1.0\r\nHost: ";
  r += rq->host().c_str();
  r += "\r\nConnection: close\r\nAccept-Encoding: identity\r\n";
  static const char* fwd[] = {"Cookie", "Content-Type", "Accept", "Accept-Language", "X-Requested-With",
                              "If-Modified-Since"};
  for (const char* name : fwd) {
    if (cacheable && strcmp(name, "If-Modified-Since") == 0) continue;
    if (rq->hasHeader(name)) {
      r += name;
      r += ": ";
      r += rq->header(name).c_str();
      r += "\r\n";
    }
  }
  if (body.size() || rq->method() == HTTP_POST) {
    if (!rq->hasHeader("Content-Type")) r += "Content-Type: application/x-www-form-urlencoded\r\n";
    r += "Content-Length: ";
    r += std::to_string(body.size());
    r += "\r\n";
  }
  r += "\r\n";
  r += body;

  AsyncWebServerRequestPtr ptr = rq->pause();
  submitFetch(st, ptr);
}

void pull(AsyncWebServerRequest* rq, const String& path) {
  auto st = std::make_shared<ProxyState>();
  st->pull = true;
  st->url = path;
  st->tries = 1;  // no automatic retry for downloads
  AsyncWebServerRequestPtr ptr = rq->pause();
  submitFetch(st, ptr);
}

void clearCache() {
  {
    Lock lk(packMx);
    packIdx.clear();
    packBytes = 0;
  }
  for (auto& n : listFiles("/c"))
    if (n != "k2" && n != "ver" && n != "pack.p") LittleFS.remove(String("/c/") + n);
}

#ifdef ESP8266
bool preload(String* why) {
  if (why) *why = "not available on the ESP8266: files are cached as they are used";
  return false;
}
void loop() { cacheLoop(); }
#else
bool preload(String* why) { return startWarm(true, why); }

// called from loop(): preload LuCI's files once the console has been idle for a while
void loop() {
  cacheLoop();
  warmLoop();
  if (!cfg.luciCache || warming || !packIdx.empty() || warmFails >= 3) {
    idleSince = 0;
    return;
  }
  if (!Console::idle()) {
    idleSince = 0;
    return;
  }
  if (!idleSince) idleSince = millis();
  uint32_t backoff = warmFails ? 300000UL * warmFails : 0;
  if (millis() - idleSince > 20000 && (!warmLast || millis() - warmLast > backoff)) {
    idleSince = 0;
    startWarm(false, nullptr);
  }
}
#endif

String statsJson() {
  String s = "{\"hits\":";
  s += hits;
  s += ",\"misses\":";
  s += misses;
  s += ",\"fetched\":";
  s += fetched;
  s += ",\"errors\":";
  s += errors;
  s += ",\"fsUsed\":";
  s += fsUsed();
  s += ",\"fsTotal\":";
  s += fsTotal();
  s += ",\"cache\":";
  s += cfg.luciCache ? "true" : "false";
  s += ",\"packFiles\":";
  s += (unsigned)packIdx.size();
  s += ",\"packBytes\":";
  s += packBytes;
  s += ",\"warming\":";
  s += warming ? "true" : "false";
  s += ",\"warmFiles\":";
  s += warmFiles;
  s += ",\"warmErr\":\"";
  s += jsonEscape(warmErr);
  s += "\"";
  s += "}";
  return s;
}

}  // namespace Proxy
