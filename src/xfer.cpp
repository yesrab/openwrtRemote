#include "web.h"
#include "xfer.h"
#include "compat.h"
#include "console.h"
#include "oled.h"
#include "settings.h"

// browser -> ESP text messages (newline separated fields):
//   "start\n<proto>\n<size>\n<name>\n<receiver command>"   proto: xmodem | xmodem1k | ymodem
//   "cancel"
//   then binary frames with file data, never more than CREDIT bytes ahead of "consumed"
// ESP -> browser:
//   "p <sent> <consumed> <total>"   progress (sent = acknowledged by the receiver)
//   "l <text>"                      log line
//   "d <0|1> <text>"                finished

static const uint8_t SOH = 0x01, STX = 0x02, EOT = 0x04, ACK = 0x06, NAK = 0x15, CAN = 0x18, CPMEOF = 0x1A;
#ifdef ESP8266
static const size_t SB_SIZE = 6 * 1024;  // allocated per transfer
#else
static const size_t SB_SIZE = 20 * 1024;
#endif

static AsyncWebSocket xws("/xws");
static StreamBufferHandle_t sb;
static volatile bool running = false;
static volatile bool cancelReq = false;
static volatile bool overflow = false;
static volatile uint32_t total = 0;
static volatile uint32_t consumed = 0;
static String proto, fname, rcvCmd;

static void say(const String& s) { xws.textAll(s); }

static uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t crc = 0;
  while (n--) {
    crc ^= (uint16_t)(*d++) << 8;
    for (int i = 0; i < 8; i++) crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
  }
  return crc;
}

// read exactly n bytes of file data (fewer at end of file); -1 on stall/cancel
static int readData(uint8_t* buf, size_t n) {
  size_t got = 0;
  uint32_t lastData = millis();
  while (got < n && consumed + got < total) {
    if (cancelReq || overflow) return -1;
    size_t want = n - got;
    if (consumed + got + want > total) want = total - consumed - got;
    size_t r = xStreamBufferReceive(sb, buf + got, want, pdMS_TO_TICKS(200));
    if (r) {
      got += r;
      lastData = millis();
    } else if (millis() - lastData > 30000) {
      return -1;  // browser stopped sending
    }
  }
  consumed += got;
  return (int)got;
}

static int waitByte(HardwareSerial& U, uint32_t ms) {
  uint32_t dl = millis() + ms;
  while ((int32_t)(dl - millis()) > 0) {
    if (cancelReq) return -2;
    int c = U.read();
    if (c >= 0) return c;
    vTaskDelay(1);
  }
  return -1;
}

static void drain(HardwareSerial& U, uint32_t quietMs, uint32_t maxMs) {
  uint32_t start = millis(), last = millis();
  while (millis() - start < maxMs) {
    if (U.read() >= 0) {
      last = millis();
      continue;
    }
    if (millis() - last >= quietMs) break;
    vTaskDelay(1);
  }
}

static void sendCancel(HardwareSerial& U) {
  for (int i = 0; i < 5; i++) U.write(CAN);
  for (int i = 0; i < 5; i++) U.write(0x08);
}

// send one block, wait for ACK; returns "" or an error
static String sendBlock(HardwareSerial& U, uint8_t seq, const uint8_t* data, size_t size, bool crc) {
  uint8_t hdr[3] = {(uint8_t)(size == 1024 ? STX : SOH), seq, (uint8_t)(0xFF - seq)};
  for (int attempt = 0; attempt < 12; attempt++) {
    U.write(hdr, 3);
    U.write(data, size);
    if (crc) {
      uint16_t c = crc16(data, size);
      U.write((uint8_t)(c >> 8));
      U.write((uint8_t)(c & 0xff));
    } else {
      uint8_t sum = 0;
      for (size_t i = 0; i < size; i++) sum += data[i];
      U.write(sum);
    }
    U.flush();
    int cans = 0;
    for (;;) {
      int r = waitByte(U, 10000);
      if (r == -2) return "cancelled";
      if (r == -1) break;  // timeout -> resend
      if (r == ACK) return "";
      if (r == NAK || r == 'C') break;
      if (r == CAN && ++cans >= 2) return "receiver cancelled";
      // other bytes: noise, keep waiting
    }
  }
  return "too many retries";
}

static void doTransfer(HardwareSerial& U, Job* job) {
  const bool ymodem = proto == "ymodem";
  bool use1k = proto != "xmodem";
  say("l receiver: " + (rcvCmd.length() ? rcvCmd : String("(already waiting)")));

  drain(U, 50, 500);
  if (rcvCmd.length()) {
    U.print(rcvCmd);
    U.print("\r");
    drain(U, 400, 3000);  // command echo and "Ready for binary download" banner
  }

  // wait for the receiver: 'C' = CRC mode, NAK = checksum mode
  bool crc = true;
  uint32_t dl = millis() + 60000;
  int c;
  for (;;) {
    c = waitByte(U, 1000);
    if (c == -2 || (int32_t)(millis() - dl) > 0) {
      job->err = c == -2 ? "cancelled" : "receiver never started (no 'C' or NAK within 60 s)";
      sendCancel(U);
      return;
    }
    if (c == 'C') break;
    if (c == NAK) {
      crc = false;
      use1k = false;  // checksum receivers only take 128-byte blocks
      break;
    }
  }
  say(String("l receiver ready, ") + (crc ? "CRC" : "checksum") + " mode, " + (use1k ? "1K" : "128 B") + " blocks");

  static uint8_t buf[1024];
  String err;

  if (ymodem) {
    memset(buf, 0, 128);
    String base = fname;
    int slash = base.lastIndexOf('/');
    if (slash >= 0) base = base.substring(slash + 1);
    size_t p = base.length() > 100 ? 100 : base.length();
    memcpy(buf, base.c_str(), p);
    p++;
    String sz = String((unsigned long)total);
    memcpy(buf + p, sz.c_str(), sz.length());
    err = sendBlock(U, 0, buf, 128, crc);
    if (err.length()) {
      job->err = "header block: " + err;
      sendCancel(U);
      return;
    }
    // receiver now asks again with 'C' for the data
    for (;;) {
      c = waitByte(U, 10000);
      if (c == 'C' || c == NAK) break;
      if (c < 0) {
        job->err = c == -2 ? "cancelled" : "receiver did not ask for data";
        sendCancel(U);
        return;
      }
    }
  }

  uint8_t seq = 1;
  uint32_t sent = 0, lastNote = 0;
  while (sent < total) {
    size_t remaining = total - sent;
    size_t bs = (use1k && remaining > 128) ? 1024 : 128;
    int n = readData(buf, bs);
    if (n <= 0) {
      job->err = cancelReq ? "cancelled" : overflow ? "flow-control overflow" : "file data stopped arriving";
      sendCancel(U);
      return;
    }
    if ((size_t)n < bs) memset(buf + n, CPMEOF, bs - n);
    err = sendBlock(U, seq, buf, bs, crc);
    if (err.length()) {
      job->err = "block " + String(seq) + ": " + err;
      sendCancel(U);
      return;
    }
    seq++;
    sent += n;
    if (millis() - lastNote > 300 || sent == total) {
      lastNote = millis();
      Oled::web("XMODEM", fname, '*', (int)(100.0f * sent / total));
      say("p " + String(sent) + " " + String((unsigned long)consumed) + " " + String((unsigned long)total));
    }
  }

  // end of transmission: EOT, (NAK), EOT, ACK
  bool acked = false;
  for (int i = 0; i < 10 && !acked; i++) {
    U.write(EOT);
    U.flush();
    c = waitByte(U, 3000);
    if (c == ACK) acked = true;
  }
  if (!acked) {
    job->err = "no ACK for end of transmission";
    return;
  }
  if (ymodem) {
    // empty header block ends the batch
    c = waitByte(U, 5000);
    if (c == 'C' || c == NAK) {
      memset(buf, 0, 128);
      sendBlock(U, 0, buf, 128, crc);
    }
  }
}

static void onEvent(AsyncWebSocket*, AsyncWebSocketClient* client, AwsEventType type, void* arg, uint8_t* data,
                    size_t len) {
  if (type != WS_EVT_DATA) return;
  AwsFrameInfo* info = (AwsFrameInfo*)arg;
  if (info->message_opcode == WS_TEXT) {
    if (!(info->final && info->index == 0 && info->len == len)) return;
    String msg;
    msg.concat((const char*)data, len);
    if (msg == "cancel") {
      cancelReq = true;
      Console::cancelCatch();
      return;
    }
    if (msg.startsWith("start\n")) {
      if (running) {
        client->text("d 0 a transfer is already running");
        return;
      }
      int a = msg.indexOf('\n', 6), b = msg.indexOf('\n', a + 1), c = msg.indexOf('\n', b + 1);
      if (a < 0 || b < 0 || c < 0) {
        client->text("d 0 bad start message");
        return;
      }
      proto = msg.substring(6, a);
      total = msg.substring(a + 1, b).toInt();
      fname = msg.substring(b + 1, c);
      rcvCmd = msg.substring(c + 1);
      consumed = 0;
      cancelReq = false;
      overflow = false;
      if (!sb) sb = xStreamBufferCreate(SB_SIZE, 1);
      if (!sb) {
        client->text("d 0 not enough free memory, try again");
        return;
      }
      xStreamBufferReset(sb);

      Job* j = new Job();
      j->raw = [j](HardwareSerial& U) { doTransfer(U, j); };
      j->done = [](Job* job) {
        running = false;
#ifdef ESP8266
        vStreamBufferDelete(sb);  // 6 KB matter here
        sb = nullptr;
#endif
        Oled::web(job->err.length() ? "Failed" : "Sent", fname, job->err.length() ? 'x' : 'v');
        say(job->err.length() ? "d 0 " + job->err : "d 1 transfer complete");
      };
      String why;
      running = true;
      if (!Console::submit(j, &why)) {
        running = false;
        delete j;
        client->text("d 0 " + why);
        return;
      }
      client->text("l queued " + proto + " " + fname + " (" + String((unsigned long)total) + " bytes)");
    }
    return;
  }
  // binary file data
  if (!running) return;
  size_t put = xStreamBufferSend(sb, data, len, 0);
  if (put < len) overflow = true;
}

namespace Xfer {

void begin(AsyncWebServer& server) {
#ifndef ESP8266
  sb = xStreamBufferCreate(SB_SIZE, 1);
#endif
  xws.onEvent(onEvent);
  xws.setFilter([](AsyncWebServerRequest* r) { return Web::authed(r); });
  server.addHandler(&xws);
}

bool active() { return running; }
size_t credit() { return SB_SIZE * 2 / 3; }

}  // namespace Xfer
