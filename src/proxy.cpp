#include "proxy.h"
#include "console.h"
#include "settings.h"
#include "util.h"
#include <LittleFS.h>
#include <memory>
#include <string>

static const size_t MAX_BODY = 24 * 1024;
static const int TMP_SLOTS = 12;
static int tmpSlot = 0;
static uint32_t hits = 0, misses = 0, fetched = 0, errors = 0;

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
      if (cacheIt && LittleFS.totalBytes() - LittleFS.usedBytes() < 220 * 1024) Proxy::clearCache();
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

  if (st->cacheable && code == 200) {
    File m = LittleFS.open(st->cachePath + ".m", "w");
    if (m) {
      m.print(ctype);
      m.close();
    }
  }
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

  // static LuCI assets: serve from the flash cache when we have them
  bool cacheable = cfg.luciCache && isGet && url.startsWith("/luci-static/");
  String cachePath;
  if (cacheable) {
    char hb[16];
    snprintf(hb, sizeof(hb), "%08lx", (unsigned long)fnv1a(target));
    cachePath = String("/c/") + hb;
    if (LittleFS.exists(cachePath) && LittleFS.exists(cachePath + ".m")) {
      File m = LittleFS.open(cachePath + ".m", "r");
      String ctype = m ? m.readString() : String("application/octet-stream");
      if (m) m.close();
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
  File d = LittleFS.open("/c");
  if (!d) return;
  std::vector<String> names;
  for (File f = d.openNextFile(); f; f = d.openNextFile()) names.push_back(String("/c/") + f.name());
  d.close();
  for (auto& n : names) LittleFS.remove(n);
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
  s += "}";
  return s;
}

}  // namespace Proxy
