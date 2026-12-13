#include "proxy.h"
#include "console.h"
#include "settings.h"
#include "util.h"
#include <LittleFS.h>
#include <map>
#include <memory>
#include <mutex>
#include <string>

static const size_t MAX_BODY = 24 * 1024;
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
static std::mutex packMx;
static String luciVer;                     // ?v= of LuCI's asset URLs; a change clears the cache
static volatile bool warming = false;
static volatile uint32_t warmFiles = 0;
static String warmErr;
static uint32_t warmLast = 0, idleSince = 0;
static int warmFails = 0;

static String ctypeFor(const String& path) {
  String p = path;
  p.toLowerCase();
  if (p.endsWith(".js")) return "application/javascript";
  if (p.endsWith(".css")) return "text/css";
  if (p.endsWith(".svg")) return "image/svg+xml";
  if (p.endsWith(".png")) return "image/png";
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
  File d = LittleFS.open("/c");
  if (!d) return;
  std::vector<String> names;
  for (File f = d.openNextFile(); f; f = d.openNextFile()) {
    String n = f.name();
    if (n.length() == 8) names.push_back(String("/c/") + n);
  }
  d.close();
  for (auto& n : names) LittleFS.remove(n);
}

static void loadPack() {
  std::lock_guard<std::mutex> lk(packMx);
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

struct WarmState {
  int mode = 0;
  File f;
  bool ok = true, done = false;
  uint32_t off = 0, expect = 0, got = 0, files = 0;
  String cur, err;
  std::vector<std::pair<String, PackEnt>> ents;
  B64Decoder b64;
  HexDecoder hex;
  uint8_t wbuf[512];
  size_t wlen = 0;

  void reset() {
    if (f) f.close();
    mode = 0;
    ok = true;
    done = false;
    off = expect = got = files = 0;
    cur = "";
    err = "";
    ents.clear();
    wlen = 0;
  }
  void flush() {
    if (wlen && f && f.write(wbuf, wlen) != wlen) ok = false;
    wlen = 0;
  }
  void put(uint8_t b) {
    if (!cur.length()) return;
    got++;
    wbuf[wlen++] = b;
    if (wlen == sizeof(wbuf)) flush();
  }
  void endFile() {
    if (!cur.length()) return;
    if (got == expect) ents.push_back({cur, PackEnt{off, got}});
    off += got;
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
      LittleFS.remove("/c/pack.p");
      f = LittleFS.open("/c/pack.p", "w");
      ok = (bool)f;
      return;
    }
    if (!mode || !ok) return;
    if (line.startsWith("@@F ")) {
      endFile();
      String r = line.substring(4);
      int sp = r.indexOf(' ');
      expect = r.substring(0, sp).toInt();
      cur = "/luci-static/" + r.substring(sp + 1);
      got = 0;
      b64 = B64Decoder();
      hex = HexDecoder();
      warmFiles = ++files;
      return;
    }
    if (line.startsWith("@@E")) {
      flush();
      endFile();
      if (f) f.close();
      done = true;
      return;
    }
    uint8_t out[3];
    for (size_t i = 0; i < line.length(); i++) {
      if (mode == 1) {
        int n = b64.feed(line[i], out);
        for (int k = 0; k < n; k++) put(out[k]);
      } else {
        int b = hex.feed(line[i]);
        if (b >= 0) put((uint8_t)b);
      }
    }
  }
};

static bool startWarm(bool manual, String* why) {
  if (warming) {
    if (why) *why = "already preloading";
    return false;
  }
  clearFiles();  // the pack replaces them, and the space is needed
  auto st = std::make_shared<WarmState>();
  auto* j = new Job();
  j->usesHelper = true;
  j->background = !manual;
  j->timeoutMs = 300000;
  j->cmd = "sh /tmp/owr.sh pack";
  j->sink = [st](const String& line) { st->onLine(line); };
  j->onRetry = [st]() { st->reset(); };
  j->done = [st](Job* job) {
    warming = false;
    warmLast = millis();
    if (!job->ok || !st->done || !st->ok || st->ents.empty()) {
      LittleFS.remove("/c/pack.p");
      warmErr = st->err.length() ? st->err : !st->ok ? String("ESP flash full") : job->ok ? String("incomplete") : job->err;
      warmFails++;
      Serial.printf("[luci] preload failed: %s\n", warmErr.c_str());
      return;
    }
    {
      std::lock_guard<std::mutex> lk(packMx);
      packIdx.clear();
      LittleFS.remove("/c/pack");
      LittleFS.rename("/c/pack.p", "/c/pack");
      File ix = LittleFS.open("/c/pack.idx", "w");
      for (auto& e : st->ents) {
        if (ix) ix.printf("%lu %lu %s\n", (unsigned long)e.second.off, (unsigned long)e.second.len, e.first.c_str());
      }
      if (ix) ix.close();
    }
    loadPack();
    warmErr = "";
    warmFails = 0;
    Serial.printf("[luci] preloaded %u files, %lu bytes\n", (unsigned)st->ents.size(), (unsigned long)packBytes);
  };
  warming = true;
  warmFiles = 0;
  if (!Console::submit(j, why)) {
    warming = false;
    delete j;
    return false;
  }
  return true;
}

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
      bool cacheIt = cacheable && statusCode() == 200;
      if (cacheIt && LittleFS.totalBytes() - LittleFS.usedBytes() < 120 * 1024) clearFiles();
      if (cacheIt) {
        bodyPath = cachePath;
      } else {
        bodyPath = String("/t/") + tmpSlot;
        tmpSlot = (tmpSlot + 1) % TMP_SLOTS;
      }
      partPath = bodyPath + ".p";
      LittleFS.remove(partPath);
      if (bodyExpect + 24 * 1024 > LittleFS.totalBytes() - LittleFS.usedBytes()) {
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

static void deliver(std::shared_ptr<ProxyState> st, AsyncWebServerRequestPtr reqPtr, Job* j) {
  auto rq = reqPtr.lock();
  if (!rq) {
    if (st->fileOk && !st->cacheable) LittleFS.remove(st->bodyPath);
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
  String ctype = "application/octet-stream";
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
               lname != "connection" && lname != "keep-alive" && lname != "date" && lname != "server")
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
    resp = rq->beginResponse(LittleFS, st->bodyPath, ctype.c_str());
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
    LittleFS.remove(st->bodyPath);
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
  AsyncWebServerResponse* resp = rq->beginResponse(LittleFS, st->bodyPath, "application/octet-stream");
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
  String hex = hexEncode((const uint8_t*)st->raw.data(), st->raw.size());
  j->pre.push_back("mkdir -p /tmp/owr; rm -f /tmp/owr/q");
  for (size_t i = 0; i < hex.length(); i += 360) {
    j->pre.push_back("echo -n " + hex.substring(i, i + 360) + ">>/tmp/owr/q");
  }
  j->cmd = "sh /tmp/owr.sh req";
  if (st->pull) {
    j->pre.clear();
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
  File d = LittleFS.open("/t");
  if (d) {
    std::vector<String> names;
    for (File f = d.openNextFile(); f; f = d.openNextFile()) names.push_back(String("/t/") + f.name());
    d.close();
    for (auto& n : names) LittleFS.remove(n);
  }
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
      std::lock_guard<std::mutex> lk(packMx);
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
    std::lock_guard<std::mutex> lk(packMx);
    packIdx.clear();
    packBytes = 0;
  }
  File d = LittleFS.open("/c");
  if (!d) return;
  std::vector<String> names;
  for (File f = d.openNextFile(); f; f = d.openNextFile()) {
    String n = f.name();
    if (n != "k2" && n != "ver" && n != "pack.p") names.push_back(String("/c/") + n);
  }
  d.close();
  for (auto& n : names) LittleFS.remove(n);
}

bool preload(String* why) { return startWarm(true, why); }

// called from loop(): preload LuCI's files once the console has been idle for a while
void loop() {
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
  s += LittleFS.usedBytes();
  s += ",\"fsTotal\":";
  s += LittleFS.totalBytes();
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
