#include "console.h"
#include "settings.h"
#include "util.h"
#include "compat.h"
#ifndef ESP8266
#include <driver/gpio.h>
#endif

// ---------------------------------------------------------------------------
// Helper script installed into the ONU's /tmp (RAM) on every new session.
// Keep it free of TAB characters (the interactive ash line editor would try to
// complete them) and keep lines short: busybox line editing is capped at 512.
// ---------------------------------------------------------------------------
#define HELPER_VER "OWR12"
static const char HELPER[] PROGMEM = R"SH(#!/bin/sh
# OpenWrt Remote helper, installed by the ESP serial bridge (lives in RAM)
V=OWR12
D=/tmp/owr
mkdir -p $D
if [ ! -f $D/uc ]; then
  T=$(ucode -e 'print(b64enc(hexdec(ARGV[0])))' 6869 2>/dev/null)
  [ "$T" = "aGk=" ] && echo 1 > $D/uc || echo 0 > $D/uc
fi
[ "$(cat $D/uc)" = 1 ] && UC=1 || UC=
enc() {
  if [ -n "$UC" ]; then
    ucode -e 'let s=b64enc(require("fs").readfile(ARGV[0]) ?? "") ?? ""; for (let i=0; i<length(s); i+=96) print(substr(s,i,96), "\n");' "$1"
  else
    hexdump -ve '48/1 "%02x" "\n"' "$1"
  fi
}
dec() {
  if [ -n "$UC" ]; then
    ucode -e 'print(hexdec(trim(require("fs").readfile(ARGV[0]) ?? "")));' "$1"
  else
    printf "$(sed 's/../\\x&/g' "$1")"
  fi
}
cgi() {
  # images without nc (XZ000-G3 v2): run LuCI's CGI and read its static files directly.
  # /ubus answers 404, LuCI then uses its own admin/ubus route
  : > $D/r
  H=$(awk '{n+=length($0)+1} /^\r?$/{print n; exit}' $D/qr)
  tail -c +$((H+1)) $D/qr > $D/qb
  head -c $H $D/qr | tr -d '\r' > $D/qh
  read -r M U X < $D/qh
  P=${U%%\?*}
  Q=
  [ "$P" = "$U" ] || Q=${U#*\?}
  P=$(printf '%b' "$(echo "$P" | sed 's/%\(..\)/\\x\1/g')")
  S=${P#/cgi-bin/}
  S=/cgi-bin/${S%%/*}
  case "$P" in
  *..*) ;;
  /cgi-bin/*)
    if [ -f "/www$S" ] && [ -x "/www$S" ]; then
      (
        while IFS= read -r L; do
          K=$(echo "${L%%:*}" | tr 'a-z-' 'A-Z_')
          case "$K" in ''|*[!A-Z0-9_]*) continue ;; esac
          L=${L#*:}
          L=${L# }
          export "HTTP_$K=$L"
          case "$K" in CONTENT_TYPE|CONTENT_LENGTH) export "$K=$L" ;; esac
        done < $D/qh
        export REQUEST_METHOD="$M" REQUEST_URI="$U" QUERY_STRING="$Q" SCRIPT_NAME="$S" PATH_INFO="${P#$S}"
        export GATEWAY_INTERFACE=CGI/1.1 SERVER_PROTOCOL=HTTP/1.0 REMOTE_ADDR=127.0.0.1
        exec "/www$S" < $D/qb
      ) > $D/c 2>/dev/null
      if [ -s $D/c ]; then
        X=$(awk '/^\r?$/{exit} /^Status:/{sub(/^Status: */,""); sub(/\r$/,""); print; exit}' $D/c)
        printf 'HTTP/1.0 %s\r\n' "${X:-200 OK}" > $D/r
        cat $D/c >> $D/r
      fi
    fi ;;
  /luci-static/*)
    if [ -f "/www$P" ]; then
      printf 'HTTP/1.0 200 OK\r\n\r\n' > $D/r
      cat "/www$P" >> $D/r
    fi ;;
  esac
  [ -s $D/r ] || printf 'HTTP/1.0 404 Not Found\r\nContent-Type: text/plain\r\n\r\nnot found\n' > $D/r
  rm -f $D/qb $D/qh $D/c
}
ncreq() {
  # minimal busybox nc quits at end of input, before the reply: keep its input open
  # through a fifo until uhttpd closes the connection (watchdog: 45 s)
  rm -f $D/f
  mkfifo $D/f
  nc 127.0.0.1 ${1:-80} < $D/f > $D/r 2>/dev/null &
  P=$!
  ( sleep 45; kill $P 2>/dev/null ) &
  W=$!
  exec 3>$D/f
  cat $D/qr >&3
  wait $P
  exec 3>&-
  kill $W 2>/dev/null
  rm -f $D/f
}
req() {
  trap '' PIPE
  dec $D/q > $D/qr
  if command -v nc >/dev/null 2>&1; then ncreq "$1"; else cgi; fi
  H=$(awk '{n+=length($0)+1} /^\r?$/{print n; exit}' $D/r)
  [ -z "$H" ] && H=$(wc -c < $D/r)
  head -c $H $D/r > $D/h
  tail -c +$((H+1)) $D/r > $D/br
  gzip -c $D/br > $D/b
  [ -n "$UC" ] && echo "@@M b64" || echo "@@M hex"
  echo "@@H $(wc -c < $D/h)"
  enc $D/h
  echo "@@B $(wc -c < $D/b) $(wc -c < $D/br)"
  enc $D/b
  echo "@@E"
  rm -f $D/q $D/qr $D/r $D/h $D/br $D/b
}
put() {
  # $1 file, $2 new|app, $3 b64|hex, $4 offset of this piece, $5 its size: with these two a piece
  # that got lost or arrived twice is noticed and can simply be sent again
  if [ "$3" = b64 ]; then
    ucode -e 'print(b64dec(trim(require("fs").readfile(ARGV[0]) ?? "")));' $D/up > $D/upd
  else
    dec $D/up > $D/upd
  fi
  if [ -n "$5" ]; then
    X=$(wc -c < $D/upd)
    [ "$X" -eq "$5" ] || { echo "piece damaged: $X of $5 bytes"; return 3; }
    X=$(cat "$1" 2>/dev/null | wc -c)
    if [ "$2" = app ] && [ "$X" -lt "$4" ]; then echo "file on the ONU is too short: $X of $4 bytes"; return 4; fi
    if [ "$2" = app ] && [ "$X" -gt "$4" ]; then dd if=/dev/null of="$1" bs=1 seek="$4" 2>/dev/null; fi
  fi
  if [ "$2" = new ]; then cat $D/upd > "$1"; else cat $D/upd >> "$1"; fi
  R=$?
  rm -f $D/up $D/upd
  echo "@@SIZE $(wc -c < "$1")"
  return $R
}
get() {
  [ -f "$1" ] || { echo "@@ERR not a regular file: $1"; return 1; }
  gzip -c "$1" > $D/b
  [ -n "$UC" ] && echo "@@M b64" || echo "@@M hex"
  echo "@@H 0"
  echo "@@B $(wc -c < $D/b) $(wc -c < "$1")"
  enc $D/b
  echo "@@E"
  rm -f $D/b
}
pack() {
  # files after #$1 (sorted), until about $2 bytes of gzip: "@@N k" = more from k, "@@E" = done
  cd /www/luci-static || { echo "@@ERR no /www/luci-static"; return 1; }
  [ -n "$UC" ] && echo "@@M b64" || echo "@@M hex"
  N=0
  T=0
  for f in $(find . -type f | sort); do
    N=$((N+1))
    [ $N -le ${1:-0} ] && continue
    if [ $T -ge ${2:-20000} ]; then
      rm -f $D/pk
      echo "@@N $((N-1))"
      return 0
    fi
    gzip -c "$f" > $D/pk
    S=$(wc -c < $D/pk)
    T=$((T+S))
    echo "@@F $S ${f#./}"
    enc $D/pk
  done
  rm -f $D/pk
  echo "@@E"
}
link() {
  for i in lan lan1 lan2 pon0 br-lan; do
    d=/sys/class/net/$i
    [ -d $d ] || continue
    echo "$i $(cat $d/operstate) $(cat $d/carrier 2>/dev/null || echo -) $(cat $d/speed 2>/dev/null || echo -) $(cat $d/duplex 2>/dev/null || echo -) $(cat $d/statistics/rx_bytes) $(cat $d/statistics/tx_bytes) $(cat $d/address)"
  done
}
ev() {
  # what can change by hand: fibre and LAN plugs. Read every few seconds, so keep it cheap
  { ubus call omci.agent status '{"device":0}' || ubus call omci.agent status; ubus call xpon.public status; } 2>/dev/null |
    grep -E '"(state|bosa_rx_power_nw|bosa_temperature_mc|rx_nw|temp_mc)":'
  for i in lan lan1 lan2; do
    [ -d /sys/class/net/$i ] || continue
    X= Y=
    read -r X 2>/dev/null < /sys/class/net/$i/carrier
    read -r Y 2>/dev/null < /sys/class/net/$i/speed
    echo "LAN $i ${X:-0} ${Y:-0}"
  done
}
oled() {
  # the few values the display shows
  ev
  read -r X Y < /proc/uptime
  echo "UP ${X%.*}"
  read -r X Y < /proc/loadavg
  echo "LOAD $X"
  awk '/^MemTotal/{t=$2} /^MemAvailable/{a=$2} END{print "MEM", t, a}' /proc/meminfo
}
status() {
  echo "##board"; ubus call system board 2>/dev/null
  echo "##info"; ubus call system info 2>/dev/null
  echo "##omci"; ubus call omci.agent status '{"device":0}' 2>/dev/null || ubus call omci.agent status 2>/dev/null
  echo "##xpon"; ubus call xpon.public status 2>/dev/null
  echo "##health"; cat /proc/gpon_health 2>/dev/null
  echo "##links"; link
  echo "##lan"; uci -q get network.lan.ipaddr; uci -q get uhttpd.main.redirect_https
  return 0
}
case "$1" in
  ver) [ -n "$UC" ] && X=b64 || X=hex; echo "$V $X $(cat /tmp/sysinfo/board_name 2>/dev/null)" ;;
  req) req "$2" ;;
  put) put "$2" "$3" "$4" "$5" "$6" ;;
  crc) gzip -1 -c "$2" | tail -c 8 | hexdump -v -e '8/1 "%02x"'; echo ;;
  get) get "$2" ;;
  status) status ;;
  oled) oled ;;
  ev) ev ;;
  links) link ;;
  pack) pack "$2" "$3" ;;
esac
)SH";

#ifdef ESP8266
static HardwareSerial& U = Serial;

// The core dumps every crash to UART0, which here is a root shell on the ONU. Once the console is
// up, the first thing the crash handler does (installing its putc) turns the TX pin into a plain
// GPIO idling high, so the dump goes nowhere. Linked with -Wl,--wrap=ets_install_putc1.
// The SDK also calls this during early boot, before flash is mapped and maybe before .bss is
// cleared: it must stay in IRAM, touch only registers and ROM, and trust nothing but the magic.
static const uint32_t TX_GUARD_MAGIC = 0x4f575238;
static volatile uint32_t txGuard = 0;
extern "C" void __real_ets_install_putc1(void (*fn)(char));
extern "C" void IRAM_ATTR __wrap_ets_install_putc1(void (*fn)(char)) {
  if (txGuard == TX_GUARD_MAGIC) {
    static_assert(DEFAULT_ONU_TX_PIN == 15, "GPF15 below is the TX pin's mux register");
    GPOS = 1 << DEFAULT_ONU_TX_PIN;  // level first, then enable, then take the pin from the UART
    GPES = 1 << DEFAULT_ONU_TX_PIN;
    GPF15 = GPFFS(GPFFS_GPIO(15));
  }
  __real_ets_install_putc1(fn);
}
#else
static HardwareSerial& U = Serial1;
#endif

// "luna-gpon: [PON-011] dying gasp interrupt" (old images) or "rtl960x-pon ...: power is failing"
// (rtl9601 releases) or "GPON dying-gasp interrupt" (TP-Link XZ000-G3): the ONU lost power (its capacitors give it a few ms to say so). Scanned on every byte read, also in the middle of jobs.
static volatile uint32_t gaspAt = 0;
static volatile uint32_t gaspCount = 0;
static void gaspScan(char c) {
  static const char* const pats[] = {"dying gasp", "power is failing", "dying-gasp interrupt"};
  static uint8_t pos[3] = {0, 0, 0};
  for (int i = 0; i < 3; i++) {
    const char* pat = pats[i];
    uint8_t& k = pos[i];
    if (c == pat[k]) {
      if (!pat[++k]) {
        gaspAt = millis() ? millis() : 1;
        gaspCount = gaspCount + 1;
        k = 0;
      }
    } else {
      k = c == pat[0] ? 1 : 0;
    }
  }
}

static int rd() {
  int c = U.read();
#ifdef ESP8266
  static uint8_t n = 0;
  if (c >= 0 && !++n) yield();  // a long burst must not starve Wi-Fi or trip the watchdog
#endif
  if (c >= 0) gaspScan((char)c);
  return c;
}

static QueueHandle_t jobQ;
static QueueHandle_t doneQ;
static StreamBufferHandle_t termIn;
static std::function<void(const uint8_t*, size_t)> termOut;
static std::function<size_t()> termClients;

static volatile uint32_t lastTermInput = 0;
static volatile uint32_t lastRx = 0;
static volatile bool busy = false;
static volatile uint32_t actAt = 0;
static SemaphoreHandle_t flashMx;
static volatile bool sessionReady = false;
static volatile bool wantRelogin = false;
static volatile bool b64Mode = false;
static const char* volatile stateStr = "unknown";
static volatile uint32_t quietUntil = 0;
static uint32_t jobsOk = 0, jobsFailed = 0;  // written by the console task only
static char lastErr[96] = "";
static char onuBoard[48] = "";  // OpenWrt board name, e.g. "tplink,xz000-g3-v2"; known after the first session
static volatile bool rawOn = false;
static volatile bool catching = false;
static volatile bool catchSpam = false;
static volatile bool catchReboot = false;
static volatile uint32_t catchUntil = 0;
static uint32_t nextId = 1;

#ifdef ESP8266
static const int QLEN = 10;
#else
static const int QLEN = 24;
#endif
static void setErr(const String& e);

// ---- UART link detection ----------------------------------------------------
// An idle UART line is driven HIGH by the sender. With the RX pin briefly switched to
// pull-down, a connected (and powered) ONU keeps it high; an open wire falls low.
static volatile bool lineDriven = true;
static volatile bool linePlugChecked = false;
static uint32_t lastLineCheck = 0;
static uint32_t nextPoke = 4000;
static volatile uint8_t garbledPct = 0;
static uint16_t gTotal = 0, gBad = 0;

#ifndef ESP8266
static bool probePin(int pin) {
  gpio_num_t p = (gpio_num_t)pin;
  gpio_pullup_dis(p);
  gpio_pulldown_en(p);
  delayMicroseconds(200);
  int high = 0;
  for (int i = 0; i < 24; i++) {
    high += gpio_get_level(p);
    delayMicroseconds(15);
  }
  gpio_pulldown_dis(p);
  gpio_pullup_en(p);
  return high >= 2;
}
static bool probeLine() { return probePin(cfg.rxPin); }
#else
// no pull-down on the ESP8266: an open wire can't be told from an idle one, so never claim "unplugged"
static bool probeLine() { return true; }
#endif

// ---- reversed TX/RX detection -------------------------------------------------
// wiring: 0 unknown, 1 normal (ONU answered on the configured pins), 2 reversed (answered only
// with the pins swapped), 3 suspected reversed (RX floats but our TX pin is driven from outside)
static volatile uint8_t wiring = 0;
static volatile bool swapFixed = false;   // we swapped the pins in software
static uint32_t lastTxProbe = 0;
static uint32_t nextAutoDetect = 6000;
static uint8_t autoDetectFails = 0;

#ifndef ESP8266
// Our TX pin, released for a moment: is something else driving it? (only called while RX
// floats, so in correct wiring the ONU is off/unplugged and the glitch reaches nobody)
static bool probeTxDriven() {
  gpio_num_t t = (gpio_num_t)cfg.txPin;
  U.flush();
  gpio_set_direction(t, GPIO_MODE_INPUT);
  bool d = probePin(cfg.txPin);
  U.setPins(cfg.rxPin, cfg.txPin);  // give the pin back to the UART
  return d;
}

static void restorePins() {
  U.setPins(cfg.rxPin, cfg.txPin);
  gpio_set_drive_capability((gpio_num_t)cfg.txPin, GPIO_DRIVE_CAP_2);
  gpio_set_drive_capability((gpio_num_t)cfg.rxPin, GPIO_DRIVE_CAP_2);
}

#else  // UART pins are fixed: nothing to probe or to swap
static bool probeTxDriven() { return false; }
static void restorePins() {}
#endif

// press Enter using the given pins and listen for anything coming back
static bool answersOn(int rx, int tx, bool weak) {
  U.flush();
#ifndef ESP8266
  U.setPins(rx, tx);
  // weakest drive: if this guess is wrong we'd be pushing against the ONU's TX output
  if (weak) gpio_set_drive_capability((gpio_num_t)tx, GPIO_DRIVE_CAP_0);
#endif
  vTaskDelay(pdMS_TO_TICKS(20));
  while (rd() >= 0) {
  }
  U.print("\r");
  U.flush();
  int n = 0;
  uint32_t t = millis();
  while (millis() - t < 800) {
    int c = rd();
    if (c < 0) {
      vTaskDelay(2);
      continue;
    }
    if (c != 0 && c != 0xFF) n++;
  }
  return n > 0;
}

// full test; result in `wiring`. Returns a human readable verdict.
static String detectWiring(bool allowFix) {
  int rx = cfg.rxPin, tx = cfg.txPin;
  if (answersOn(rx, tx, false)) {
    restorePins();
    wiring = 1;
    lastRx = millis();
    return "ok: the ONU answers on RX=GPIO" + String(rx) + " TX=GPIO" + String(tx);
  }
#ifdef ESP8266
  wiring = 0;
  return "no answer: TX/RX swapped (swap the wires, the ESP8266 can't do it in software), ONU off, still booting, GND missing or wrong baud";
#else
  bool rev = answersOn(tx, rx, true);
  restorePins();
  if (!rev) {
    wiring = 0;
    return "no answer on either pin order: ONU off, still booting, GND missing or wrong baud";
  }
  wiring = 2;
  if (allowFix) {
    cfg.rxPin = tx;
    cfg.txPin = rx;
    saveSettings();
    restorePins();
    swapFixed = true;
    wiring = 1;
    sessionReady = false;
    lastRx = millis();
    lineDriven = true;
    setErr("TX/RX were reversed: swapped in software");
    return "reversed wiring: fixed in software, now RX=GPIO" + String(cfg.rxPin) + " TX=GPIO" + String(cfg.txPin);
  }
  return "reversed wiring: the ONU answers only with TX/RX swapped (swap the wires or press 'swap pins')";
#endif
}

static void updateLine(bool force) {
  if (!force && millis() - lastLineCheck < 2000) return;
  lastLineCheck = millis();
  linePlugChecked = true;
  if (lastRx && millis() - lastRx < 1500) {  // data is flowing: obviously connected
    lineDriven = true;
    return;
  }
  bool d = probeLine();
  if (!d) {
    // pulling an open line low looks like a break: drop the junk it produced
    vTaskDelay(pdMS_TO_TICKS(2));
    while (rd() >= 0) {
    }
  }
  lineDriven = d;
  if (d) {
    if (wiring == 3) wiring = 0;
  } else if (wiring == 1 || wiring == 2) {
    wiring = 0;  // cable pulled: forget the old verdict
  } else if (millis() - lastTxProbe > 10000) {
    lastTxProbe = millis();
    if (probeTxDriven()) wiring = 3;
    else if (wiring == 3) wiring = 0;
  }
}

// rough "is this text?" meter: lots of control/high bytes means wrong baud rate
static void noteByte(uint8_t c) {
  actAt = millis();
  bool bad = (c < 0x20 && c != '\r' && c != '\n' && c != '\t' && c != 0x1b && c != 0x08 && c != 0x07) || c >= 0x80;
  gTotal++;
  if (bad) gBad++;
  if (gTotal >= 256) {
    garbledPct = gBad * 100 / gTotal;
    gTotal = gBad = 0;
  }
}

static const char* linkState() {
  if (wiring == 2) return "reversed";
  if (wiring == 3) return "reversed?";
  if (linePlugChecked && !lineDriven) return "unplugged";
  if (lastRx && millis() - lastRx < 180000) return garbledPct > 30 ? "garbled" : "alive";
  return "silent";
}

// rolling tail of received characters, for prompt matching
static char tail[512];
static size_t tailLen = 0;

static void tailPush(char c) {
  if (c == 0) c = '?';
  if (tailLen >= sizeof(tail) - 1) {
    memmove(tail, tail + 256, tailLen - 256);
    tailLen -= 256;
  }
  tail[tailLen++] = c;
  tail[tailLen] = 0;
}
static void tailClear() {
  tailLen = 0;
  tail[0] = 0;
}

static void setErr(const String& e) {
  strlcpy(lastErr, e.c_str(), sizeof(lastErr));
}

static void drainInput(uint32_t quietMs, uint32_t maxMs = 1500) {
  uint32_t start = millis(), last = millis();
  while (millis() - start < maxMs) {
    int c = rd();
    if (c >= 0) {
      last = millis();
      lastRx = last;
      continue;
    }
    if (millis() - last >= quietMs) break;
    vTaskDelay(1);
  }
}

static int waitFor(const char* const* pats, int n, uint32_t timeoutMs) {
  uint32_t dl = millis() + timeoutMs;
  while ((int32_t)(dl - millis()) > 0) {
    int c = rd();
    if (c < 0) {
      vTaskDelay(2);
      continue;
    }
    lastRx = millis();
    tailPush((char)c);
    for (int i = 0; i < n; i++)
      if (strstr(tail, pats[i])) return i;
  }
  return -1;
}

static String lineBuf;

// read one line (without CR/LF); false on timeout
static bool readLine(String& line, uint32_t deadline) {
  while ((int32_t)(deadline - millis()) > 0) {
    int c = rd();
    if (c < 0) {
      vTaskDelay(1);
      continue;
    }
    lastRx = millis();
    tailPush((char)c);
    if (c == '\n') {
      line = lineBuf;
      lineBuf = "";
      return true;
    }
    if (c == '\r') continue;
    if (c == 0) c = '?';
    lineBuf += (char)c;
    if (lineBuf.length() > 4096) {
      line = lineBuf;
      lineBuf = "";
      return true;
    }
  }
  return false;
}

// type a raw line and wait until the shell has echoed it back
static void sendPre(const String& l) {
  U.print(l);
  U.print("\r");
  String dummy;
  readLine(dummy, millis() + 1500);
}

static bool execWrapped(const String& cmd, uint32_t timeoutMs, const std::function<void(const String&)>& onLine,
                        int& code, String& err) {
  uint32_t id = nextId++;
  String sMark = String("__OWR_S") + id + "__";
  String eMark = String("__OWR_E") + id + "__";
  String eEcho = String("__OWR_E\"\"") + id + "__";
  code = -1;

  // 1) sync: wait for the start marker, which also flushes the echo of anything typed before
  lineBuf = "";
  U.print(String("echo __OWR_S\"\"") + id + "__\r");
  String l;
  uint32_t dl = millis() + 8000;
  bool synced = false;
  while (readLine(l, dl)) {
    if (l.indexOf(sMark) >= 0) {
      synced = true;
      break;
    }
  }
  if (!synced) {
    err = "no response from ONU shell";
    return false;
  }

  // 2) the command runs in a subshell with stdin from /dev/null, so it can neither eat
  //    the end marker nor hang waiting for input; the marker line is on its own line,
  //    so a trailing '&' or '#' in the command cannot swallow it
  U.print(String("( ") + cmd + "\r) </dev/null; echo " + eEcho + " $?\r");

  bool capturing = false;
  dl = millis() + timeoutMs;
  while (readLine(l, dl)) {
    int p = l.indexOf(eMark);
    if (p >= 0) {
      code = l.substring(p + eMark.length()).toInt();
      return true;
    }
    if (!capturing) {
      if (l.indexOf(eEcho) >= 0) capturing = true;  // echo of our own input ends here
      continue;
    }
    onLine(l);
  }
  err = "timeout";
  U.write(0x03);  // ^C whatever is still running
  return false;
}

static bool deployHelper(String& err) {
  sendPre("rm -rf /tmp/owr; cat > /tmp/owr.sh <<'OWREOF'");
  const char* p = HELPER;
  String line;
  while (char c = (char)pgm_read_byte(p++)) {  // byte access: PROGMEM on the ESP8266
    if (c != '\n') {
      line += c;
      continue;
    }
    sendPre(line);
    line = "";
  }
  if (line.length()) sendPre(line);
  sendPre("OWREOF");
  return true;
}

static bool initSession(String& err) {
  int code;
  auto ignore = [](const String&) {};
  if (cfg.quietKernel) execWrapped("dmesg -n 1 2>/dev/null", 4000, ignore, code, err);

  for (int attempt = 0; attempt < 2; attempt++) {
    String out;
    auto cap = [&](const String& l) { out += l; out += '\n'; };
    if (!execWrapped("sh /tmp/owr.sh ver 2>/dev/null", 8000, cap, code, err)) return false;
    out.trim();
    if (out.startsWith(HELPER_VER)) {
      // "OWR8 b64 tplink,xz000-g3-v2"
      int sp = out.indexOf(' '), sp2 = out.indexOf(' ', sp + 1);
      b64Mode = out.substring(sp + 1).startsWith("b64");
      strlcpy(onuBoard, sp2 > 0 ? out.substring(sp2 + 1).c_str() : "", sizeof(onuBoard));
      sessionReady = true;
      return true;
    }
    stateStr = "installing helper";
    deployHelper(err);
  }
  err = "could not install helper script on ONU";
  return false;
}

static bool ensureShell(String& err) {
  updateLine(true);
  if (!lineDriven) {
    err = wiring == 3 ? "TX/RX look reversed: run 'detect wiring' in Setup"
                      : "ONU not connected: no signal on RX GPIO" + String(cfg.rxPin) + " (unplugged, ONU off, or TX/RX swapped)";
    stateStr = "unplugged";
    return false;
  }
  if ((int32_t)(quietUntil - millis()) > 0) {
    err = "ONU is booting, try again shortly";
    stateStr = "booting";
    return false;
  }
  if (wantRelogin) {
    wantRelogin = false;
    sessionReady = false;
  }
  static const char* const pats[] = {"__OWR_R1DY__", "ogin:", "assword:", "ress Enter", "9601D#", "ogin incorrect", "U-Boot> "};
  static const char* const afterUser[] = {"assword:", "# ", "$ "};
  for (int attempt = 0; attempt < 6; attempt++) {
    drainInput(30, 600);
    tailClear();
    U.write(0x15);  // ^U: drop any half-typed line
    // $((1)) is only evaluated by a real shell: U-Boot has an echo too and would pass for one
    U.print("echo __OWR_R$((1))DY__\r");
    int r = waitFor(pats, 7, attempt == 0 ? 1200 : 2500);
    switch (r) {
      case 0:
        drainInput(40, 400);
        stateStr = "ready";
        return true;
      case 1:
        stateStr = "logging in";
        sessionReady = false;
        drainInput(100, 500);
        tailClear();
        U.print(cfg.onuUser + "\r");
        if (waitFor(afterUser, 3, 4000) == 0) {
          U.print(cfg.onuPass + "\r");
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
        break;
      case 2:
        sessionReady = false;
        U.print(cfg.onuPass + "\r");
        vTaskDelay(pdMS_TO_TICKS(2000));
        break;
      case 3:
        sessionReady = false;
        U.print("\r");
        vTaskDelay(pdMS_TO_TICKS(1000));
        break;
      case 4:  // stock U-Boot prompt
      case 6:  // U-Boot 2026.x prompt
        // someone interrupted autoboot (maybe us): continue booting
        U.print("boot\r");
        quietUntil = millis() + 90000;
        sessionReady = false;
        err = "ONU was halted in U-Boot; sent 'boot'";
        stateStr = "booting";
        return false;
      case 5:
        err = "ONU login incorrect: check the ONU password in Setup";
        stateStr = "login failed";
        sessionReady = false;
        return false;
      default:
        sessionReady = false;
        if (attempt >= 1) U.write(0x03);  // ^C: maybe something is running in the foreground
        break;
    }
  }
  err = "no shell on the console (check wiring, baud and ONU password)";
  stateStr = "no response";
  return false;
}

static void finish(Job* j) {
  if (j->ok) jobsOk++;
  else {
    jobsFailed++;
    setErr(j->err);
  }
  xQueueSend(doneQ, &j, portMAX_DELAY);
}

static void runJobInner(Job* j);
static void runJob(Job* j) {
  xSemaphoreTake(flashMx, portMAX_DELAY);  // no flash writes while we receive
  runJobInner(j);
  xSemaphoreGive(flashMx);
}

static void runJobInner(Job* j) {
  busy = true;
  if (j->raw) {
    stateStr = "transfer";
    j->raw(U);
    j->ok = j->err.length() == 0;
    stateStr = rawOn ? "maintenance" : "unknown";
    sessionReady = false;
    busy = false;
    finish(j);
    return;
  }
  String err;
  for (int attempt = 0; attempt < 2; attempt++) {
    if (!ensureShell(err)) {
      j->ok = false;
      j->err = err;
      break;
    }
    if (!sessionReady && !initSession(err)) {
      j->ok = false;
      j->err = err;
      stateStr = "helper failed";
      break;
    }
    if (j->prep) j->prep(j);
    for (auto& l : j->pre) sendPre(l);
#ifdef ESP8266
    if (j->prep) std::vector<String>().swap(j->pre);  // typed: free it before the answer comes in
#endif

    j->out = "";
    j->truncated = false;
    int code = -1;
    bool ok = execWrapped(j->cmd, j->timeoutMs,
                          [j](const String& line) {
                            if (j->sink) {
                              j->sink(line);
                              return;
                            }
                            if (j->out.length() + line.length() + 1 > j->maxOut) {
                              j->truncated = true;
                              return;
                            }
                            j->out += line;
                            j->out += '\n';
                          },
                          code, err);
    j->exitCode = code;
    j->ok = ok;
    j->err = ok ? "" : err;
    if (!ok) {
      sessionReady = false;
      break;
    }
    // helper vanished (ONU rebooted, /tmp cleared): redeploy and retry once
    if (j->usesHelper && (code == 127 || code == 2) && attempt == 0) {
      sessionReady = false;
      if (j->onRetry) j->onRetry();
      continue;
    }
    stateStr = "ready";
    break;
  }
  busy = false;
  finish(j);
}

// prompt swallowing after hidden jobs
static uint32_t swallowUntil = 0;
static char sbuf[96];
static size_t slen = 0;
static bool promptOnly(const char* b) {  // optional blank lines, then one line ending in "# " / "$ "
  const char* p = b;
  while (*p == '\r' || *p == '\n') p++;
  return !strchr(p, '\n');
}
static void swallowFlush(uint8_t* obuf, size_t& olen) {
  if (slen && olen + slen <= 1024) {
    memcpy(obuf + olen, sbuf, slen);
    olen += slen;
  }
  slen = 0;
  swallowUntil = 0;
}

// one round of the console loop: a task on the ESP32, called from loop() on the ESP8266
static void consoleStep() {
  static uint8_t obuf[1024];
  static uint8_t ibuf[256];
  static size_t olen = 0;
  static uint32_t lastFlush = millis();
  {
    Job* j = nullptr;
    if (xQueueReceive(jobQ, &j, 0) == pdTRUE && j) {
      if (olen && termOut) termOut(obuf, olen);
      olen = 0;
      runJob(j);
      swallowUntil = millis() + 400;  // the shell prints a fresh prompt after every hidden job: keep it off the terminal
      slen = 0;
      return;
    }

    bool idle = true;
    // console -> terminal clients
    while (olen < sizeof(obuf)) {
      int c = rd();
      if (c < 0) break;
      idle = false;
      if (c == 0) continue;  // break/framing junk
      lastRx = millis();
      noteByte((uint8_t)c);
      tailPush((char)c);
      if (swallowUntil) {
        sbuf[slen++] = (char)c;
        sbuf[slen] = 0;
        if (slen >= 2 && (!strcmp(sbuf + slen - 2, "# ") || !strcmp(sbuf + slen - 2, "$ ")) && promptOnly(sbuf)) {
          swallowUntil = 0;  // it was just the prompt: drop it
          slen = 0;
        } else if (slen >= sizeof(sbuf) - 1) {
          swallowFlush(obuf, olen);
        }
        continue;
      }
      obuf[olen++] = (uint8_t)c;
      if (catching) continue;
      if (c == '\n' && !rawOn) {
        if (strstr(tail, "U-Boot") || strstr(tail, "Hit any key")) {
          quietUntil = millis() + 75000;  // let the ONU boot in peace (ends early at the console prompt)
          sessionReady = false;
          stateStr = "booting";
          tailClear();
        } else if (strstr(tail, "ress Enter to activate") || strstr(tail, "ogin:")) {
          sessionReady = false;
          // boot finished: the console is ready, no need to wait out the quiet period
          if ((int32_t)(quietUntil - millis()) > 3000) quietUntil = millis() + 3000;
          if (!strcmp(stateStr, "booting")) stateStr = "unknown";
          tailClear();
        }
      }
    }
    if (swallowUntil && (int32_t)(millis() - swallowUntil) > 0) swallowFlush(obuf, olen);  // not a prompt after all
    if (catching) {
      if (catchReboot) {
        catchReboot = false;
        U.print("\r");
        vTaskDelay(pdMS_TO_TICKS(200));
        U.print("reboot\r");
      }
      if (!catchSpam && (strstr(tail, "U-Boot") || strstr(tail, "Hit any") || strstr(tail, "utoboot") ||
                         strstr(tail, "Press") )) {
        catchSpam = true;
      }
      static uint32_t lastSpam = 0;
      if (catchSpam && millis() - lastSpam >= 40) {
        lastSpam = millis();
        U.write(0x03);  // Ctrl-C: "any key" for autoboot, harmless at the prompt
      }
      const char* hit = strstr(tail, "9601D#");      // stock U-Boot 2011.12
      if (!hit) hit = strstr(tail, "U-Boot> ");      // U-Boot 2026.x (rtl9601 releases)
      if (!hit) hit = strstr(tail, "=> ");
      if (catchSpam && hit) {
        catching = false;
        catchSpam = false;
        const char* m = "\r\n\x1b[33m[OpenWrt Remote] stopped in U-Boot - press Enter\x1b[0m\r\n";
        size_t ml = strlen(m);
        if (olen + ml < sizeof(obuf)) {
          memcpy(obuf + olen, m, ml);
          olen += ml;
        }
        tailClear();
      } else if ((int32_t)(millis() - catchUntil) > 0) {
        catching = false;
        catchSpam = false;
      }
    }
    if (olen && (olen >= 900 || millis() - lastFlush >= 25)) {
      if (termOut && termClients && termClients() > 0) termOut(obuf, olen);
      olen = 0;
      lastFlush = millis();
    }

    // terminal clients -> console
    size_t m = xStreamBufferReceive(termIn, ibuf, sizeof(ibuf), 0);
    if (m) {
      idle = false;
      actAt = millis();
      U.write(ibuf, m);
    }
    if (idle) {
      updateLine(false);
      // automatic wiring check: when the ONU looks reversed, or is wired but silent
      bool silent = lineDriven && (!lastRx || millis() - lastRx > 30000);
      if ((wiring == 3 || (silent && wiring != 1)) && !rawOn && !catching &&
          (int32_t)(millis() - nextAutoDetect) > 0 && (int32_t)(quietUntil - millis()) <= 0 &&
          (!termClients || termClients() == 0)) {
        String v = detectWiring(cfg.autoSwap);
        Dbg.println("[uart] " + v);
        autoDetectFails = wiring == 1 ? 0 : (autoDetectFails < 6 ? autoDetectFails + 1 : 6);
        nextAutoDetect = millis() + 30000UL * (1 + autoDetectFails * 2);  // back off while nobody answers
      }
      if (!lineDriven) {
        stateStr = "unplugged";
      } else if (!strcmp(stateStr, "unplugged")) {
        stateStr = "unknown";
      }
      // nothing heard for a while: press Enter once to see if anyone's there
      // (never in maintenance mode: Enter repeats the last command in U-Boot)
      if (lineDriven && !rawOn && !catching && (int32_t)(millis() - nextPoke) > 0 &&
          (int32_t)(quietUntil - millis()) <= 0 && (!termClients || termClients() == 0) &&
          (!lastRx || millis() - lastRx > 120000)) {
        U.print("\r");
      }
      if ((int32_t)(millis() - nextPoke) > 0) nextPoke = millis() + 120000;
      vTaskDelay(pdMS_TO_TICKS(4));
    }
  }
}

#ifndef ESP8266
static void consoleTask(void*) {
  for (;;) consoleStep();
}
#endif

namespace Console {

void begin() {
  flashMx = xSemaphoreCreateMutex();
  jobQ = xQueueCreate(QLEN, sizeof(Job*));
  doneQ = xQueueCreate(QLEN + 4, sizeof(Job*));
#ifdef ESP8266
  termIn = xStreamBufferCreate(1024, 1);
  // The receive interrupt keeps running during flash writes (it lives in IRAM), so this only has to
  // cover the time loop() is away: 4 KB = 350 ms at 115200, a flash erase takes about 100 ms.
  U.setRxBufferSize(4096);
  U.begin(cfg.baud);
  U.swap();  // RX=GPIO13 TX=GPIO15
  txGuard = TX_GUARD_MAGIC;
#else
  termIn = xStreamBufferCreate(2048, 1);
  U.setRxBufferSize(16384);
  U.begin(cfg.baud, SERIAL_8N1, cfg.rxPin, cfg.txPin);
  xTaskCreate(consoleTask, "console", 8192, nullptr, 2, nullptr);
#endif
}

bool submit(Job* job, String* why) {
  if (job->cmd.length() > 470) {
    if (why) *why = "command too long (max 470 chars)";
    return false;
  }
  if ((rawOn || catching) && !job->raw) {
    if (why) *why = "maintenance mode is on (Recovery tab)";
    return false;
  }
  UBaseType_t waiting = uxQueueMessagesWaiting(jobQ);
  if (job->background) {
    if (termClients && termClients() > 0 && millis() - lastTermInput < 20000) {
      if (why) *why = "terminal in use";
      return false;
    }
    if (waiting > 1 || (int32_t)(quietUntil - millis()) > 0) {
      if (why) *why = "console busy";
      return false;
    }
  }
  if ((job->urgent ? xQueueSendToFront(jobQ, &job, 0) : xQueueSend(jobQ, &job, 0)) != pdTRUE) {
    if (why) *why = "queue full";
    return false;
  }
  return true;
}

void loopTick() {
#ifdef ESP8266
  consoleStep();
#endif
  Job* j = nullptr;
  while (xQueueReceive(doneQ, &j, 0) == pdTRUE) {
    if (j->done) j->done(j);
    delete j;
  }
}

void termInput(const uint8_t* data, size_t len) {
  lastTermInput = millis();
  xStreamBufferSend(termIn, data, len, 0);
}

void setTermOutput(std::function<void(const uint8_t*, size_t)> out, std::function<size_t()> clients) {
  termOut = out;
  termClients = clients;
}

bool helperB64() { return b64Mode; }

String wiringDetect(bool allowFix) { return detectWiring(allowFix); }

void swapPins() {
#ifndef ESP8266
  int t = cfg.rxPin;
  cfg.rxPin = cfg.txPin;
  cfg.txPin = t;
  saveSettings();
  restorePins();
  swapFixed = !swapFixed;
  wiring = 0;
  sessionReady = false;
#endif
}

bool lineProbe() {
  updateLine(true);
  return lineDriven;
}

void forceRelogin() { wantRelogin = true; }

void setRawMode(bool on) {
  rawOn = on;
  if (!on) {
    catching = false;
    catchSpam = false;
    quietUntil = 0;
    stateStr = "unknown";
  } else {
    stateStr = "maintenance";
  }
  sessionReady = false;
}
bool rawMode() { return rawOn; }

void catchUboot(bool reboot) {
  rawOn = true;
  stateStr = "maintenance";
  sessionReady = false;
  tailClear();
  catchSpam = false;
  catchUntil = millis() + 180000;
  catchReboot = reboot;
  catching = true;
}
void cancelCatch() {
  catching = false;
  catchSpam = false;
}

const char* stateName() { return stateStr; }
const char* linkName() { return linkState(); }
const char* boardName() { return onuBoard; }
uint32_t gaspTime() { return gaspAt; }
uint32_t activityAt() { return busy ? millis() : actAt; }
bool jobRunning() { return busy; }
bool termUsed(uint32_t ms) { return termClients && termClients() > 0 && lastTermInput && millis() - lastTermInput < ms; }
bool flashTry() { return flashMx && xSemaphoreTake(flashMx, 0) == pdTRUE; }
void flashEnd() { xSemaphoreGive(flashMx); }
bool idle() {
  return sessionReady && !busy && !rawOn && !catching && uxQueueMessagesWaiting(jobQ) == 0 &&
         (int32_t)(quietUntil - millis()) <= 0;
}

String statusJson() {
  String s = "{\"state\":\"";
  s += stateStr;
  s += "\",\"busy\":";
  s += busy ? "true" : "false";
  s += ",\"queue\":";
  s += uxQueueMessagesWaiting(jobQ);
  s += ",\"session\":";
  s += sessionReady ? "true" : "false";
  s += ",\"transfer\":\"";
  s += b64Mode ? "base64" : "hex";
  s += "\",\"onu\":\"" + jsonEscape(onuBoard);
  s += "\",\"ok\":";
  s += jobsOk;
  s += ",\"failed\":";
  s += jobsFailed;
  s += ",\"lastRxAgo\":";
  s += lastRx ? (millis() - lastRx) : -1;
  s += ",\"link\":\"";
  s += linkState();
  s += "\",\"garbled\":";
  s += garbledPct;
  s += ",\"rxPin\":";
  s += cfg.rxPin;
  s += ",\"wiring\":\"";
  s += wiring == 1 ? "normal" : wiring == 2 ? "reversed" : wiring == 3 ? "suspect" : "unknown";
  s += "\",\"swapFixed\":";
  s += swapFixed ? "true" : "false";
  s += ",\"txPin\":";
  s += cfg.txPin;
  s += ",\"raw\":";
  s += rawOn ? "true" : "false";
  s += ",\"catching\":";
  s += catching ? "true" : "false";
  s += ",\"gasps\":";
  s += gaspCount;
  s += ",\"gaspAgo\":";
  s += gaspAt ? (long)(millis() - gaspAt) : -1L;
  s += ",\"lastError\":\"";
  s += jsonEscape(lastErr);
  s += "\"}";
  return s;
}

}  // namespace Console
