# AGENTS.md — OpenWrt Remote

ESP32-C3 Super Mini firmware (also builds for the ESP8266 NodeMCU, see below) that sits on the UART of a VSOL V2802RH ONU running OpenWrt
(https://github.com/AliLostInTheDark/openwrt-rtkpon) and serves a web UI over Wi-Fi: dashboard
(PON / LAN status), web terminal, U-Boot catch + XMODEM/1K transfers, file push/pull, LuCI tunnelled
over serial, reset-button control, OTA. A setup access point comes up when no Wi-Fi is configured.

## Build and flash

- Toolchain: pioarduino PlatformIO (Arduino-ESP32 core 3.x on IDF 5.x), env `esp32c3`.
- Build from **PowerShell**, not Git Bash (Git Bash breaks the build):
  `& "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe" run -e esp32c3`
- `tools/embed_web.py` (pre-script) gzips `web/index.html` into `src/web_ui.h`. Never edit
  `src/web_ui.h` by hand; edit `web/index.html` and rebuild.
- Flash is ~86% full (1.7 MB app partition, see `partitions.csv`). Watch size when adding features.
- OTA over HTTP (keeps NVS settings):
  `curl -F "firmware=@.pio/build/esp32c3/firmware.bin;filename=firmware.bin" http://<esp-ip>/api/update`
  Needs auth once a web password is set (basic auth header or login cookie). Agents must not enter
  the user's passwords; if OTA returns 401, ask the user to upload via Setup → firmware update.
- **Do not open the ESP's USB serial port (COM port) to capture logs: it resets the ESP.**
- Check UI JS before building: extract the `<script>` blocks and run `node --check`.

## ESP8266 port (env `nodemcuv2`)

- Build both envs after touching shared code: `pio.exe run -e esp32c3` and `-e nodemcuv2`.
- `src/compat.*` holds the chip differences: a single-threaded stand-in for the FreeRTOS calls we use,
  `Preferences` on LittleFS (`/nvs.<ns>`), and `fsUsed()`, `listFiles()`, `maxAllocHeap()` etc. Use those
  helpers and `Dbg` (not `Serial`) in shared code: on the ESP8266 `Serial` **is** the ONU console.
- No tasks: `consoleStep()` runs from `loop()`. `vTaskDelay()` in console/raw jobs also runs `compatPump`
  (Wi-Fi, web, button). Web handlers run in the network context there: never `delay()`/`yield()` in them.
- UART0 swapped to GPIO13 (RX) / GPIO15 (TX), fixed. No pull-downs, so no line probing or software swap.
- Crash dumps would be typed into the ONU's root shell: `__wrap_ets_install_putc1` in `console.cpp` parks
  the TX pin first. Keep the `-Wl,--wrap` flag, and keep that function
  `IRAM_ATTR` and register-only: the SDK calls it before flash is mapped (in flash = boot loop).
- RAM: ~37 KB before Wi-Fi. Big strings go in PROGMEM (byte access only through `pgm_*` / `_P`), LuCI
  bodies over 6 KB are streamed to flash (its UART ISR is in IRAM, so flash writes don't drop bytes), and
  there is no LuCI preload.

## TP-Link XZ000-G3 v1/v2 (second supported ONU)

- Airoha EN751221; board names `tplink,xz000-g3-v1` / `-v2`. The helper's `ver` returns the board name,
  `/api/info` has it as `console.onu`, and the UI switches on `isG3` (classes `g3only` / `rtkonly`).
- Netdevs `lan`, `pon0`, `br-lan`. No `omcid`, `xpon-agent`, `xpon-diag`, `xpon.public` or `/proc/gpon_*`.
- `omci.agent` applies UCI commits by itself (2 s poll) and has no `re_register`: toggle `agent_set enabled`.
- v2 (4 MB) BusyBox lacks `nc`, `df`, `free`, `vi`, `which`, `uptime`, and there is no `logread`. The helper's
  `cgi()` serves LuCI without `nc`. Give commands in the UI a fallback.
- U-Boot prompt `U-Boot> `, no `saveenv`. Flash: u-boot 0x0, factory 0x40000 (MAC, laser calibration, PON
  identity: never erase), firmware 0x50000.
- Reset key: GPIO 0, active-low, same `/etc/rc.button/reset` timing as below.

## Hardware (ESP32-C3)

| Function | GPIO | Notes |
|---|---|---|
| UART RX (from ONU TX) | 3 | `cfg.rxPin`, auto-swap detects reversed TX/RX |
| UART TX (to ONU RX) | 4 | `cfg.txPin` |
| Reset button | 5 | `cfg.btnPin`, via 1 kΩ to the button's pulled-up pad; open-drain only, never driven high |
| OLED SDA / SCL | 6 / 7 | `cfg.sdaPin` / `cfg.sclPin`; NodeMCU: GPIO4 (D2) / GPIO14 (D5) |
| Blue LED | 8 | active low; off when idle, flickers on ONU traffic |
| BOOT button | 9 | strapping pin |

- Avoid 2, 8, 9 (strapping), 20/21 (ROM boot log) for new wiring. Spare: 10 (6 and 7 too without an OLED).
- ONU reset key: GPIO 19, active-low, `gpio-keys` (older images: `gpio-keys-polled` 100 ms), standard `/etc/rc.button/reset`
  (release < 1 s = reboot, ≥ 5 s = factory reset). Holds of 1–4 s do nothing: safe for tests.
- On power loss the ONU prints `power is failing` (rtl9601 releases) or `luna-gpon: [PON-011] dying gasp
  interrupt` (older images), the XZ000-G3 `GPON dying-gasp interrupt`; the console scanner counts all three.
- U-Boot prompt: `U-Boot>` (2026.x, rtl9601 releases) or `9601D#` (stock 2011.12). Flash layout of the
  releases: u-boot 0x0, env 0x2b000, factory 0x2c000 (identity + laser calibration, never erase),
  firmware 0x30000.
- PON settings are applied by restarting `omcid`; `xpon-agent` only sets gpon/epon mode there.
  `/proc/gpon_*` is gone, use `xpon-diag`.

## Source map

- `src/main.cpp` — setup/loop wiring.
- `src/compat.*` — ESP32 / ESP8266 differences.
- `src/settings.*` — `cfg` struct, NVS namespace `owr` (short keys). Add fields in load + save + web
  cfg JSON + settings handler + export.
- `src/console.*` — owns Serial1. One FreeRTOS task: routes ONU bytes to terminal clients and runs a
  job queue (framed shell commands, login, helper deploy, U-Boot catch, raw mode). Urgent jobs go to
  the queue front. After each hidden job the trailing shell prompt is swallowed so it doesn't leak
  into the terminal.
- Helper script `/tmp/owr.sh` on the ONU, deployed by heredoc from `console.cpp` (`HELPER_VER`,
  currently `OWR12`; bump it when the script changes). Rules: no tabs, lines < 512 chars, POSIX/busybox
  only (busybox `nc` has no `-w` and exits at EOF of stdin).
- `src/proxy.*` — LuCI over serial. Requests are executed on the ONU against uhttpd on 127.0.0.1,
  gzipped, sent back. Static files are preloaded into a LittleFS pack (`/c/pack` + `/c/pack.idx`),
  keyed by path, invalidated by the `?v=` version (`/c/ver`).
- `src/web.*` — AsyncWebServer routes, `/ws` terminal socket, login (cookie session + basic auth
  fallback, `Web::authed()`), settings, OTA, button API.
- `src/xfer.*` — XMODEM/1K over its own websocket.
- `src/upgrade.*` — runs `sysupgrade` on the ONU as a raw console job and follows the restart. Types nothing after the
  command: a key would stop U-Boot's countdown. The page copies and checks the image before.
- `tools/check.py` — UI and ONU-helper checks without a board; CI (`.github/workflows/firmware.yml`) runs it. Bump
  `FW_VERSION` in `web.cpp` along with a release tag.
- `src/hw.*` — reset-button driver (press/down/up, line probe) and LED.
- `src/oled.*` — optional SH1106 / SSD1306 display. No frame buffer: one 8-pixel page is drawn and sent per
  `loop()`, unchanged pages are skipped. A scene is a function in `scenes[]` that draws with `box`, `text`,
  `medium`, `large`, `arc`, `headline`...; `src/fonts.h` is Inter SemiBold (OFL) as 1-bit columns.
  `ox` slides it, `T` is the frame time. No `sscanf` (costs 15 KB). `Oled::ready()` ends setup:
  before it the console queues don't exist. Never probe I2C on `cfg.btnPin` (it would press the ONU's reset
  button), and never poll while the console is active (typing stops U-Boot's countdown).
  Notices: `post(true, ...)` for events at the device, `Oled::web()` / `ev()` in the UI for web actions; the former win.
- `src/wifi_mgr.*` — STA + setup AP + captive portal.
- `web/index.html` — whole UI in one file (vanilla JS, xterm.js from CDN).

## Hard-won rules

- **Flash writes drop UART bytes.** A LittleFS write/erase stalls long enough to overflow the 128-byte
  UART FIFO. Never write flash while a console job is receiving: take `Console::flashTry()` /
  `flashEnd()` (the mutex `runJob` holds) and buffer responses in RAM (≤ 60 KB) first.
- Keep heap headroom: batches need ≥ 32 KB contiguous (`ESP.getMaxAllocHeap()`).
- Long-polling LuCI pages (open browser tabs) keep the console busy and stall `/api/exec`.
- Test requests to LuCI with an arbitrary `?v=` change the stored version and wipe the pack.
- In the UI, don't use globals named like element ids (`window.term` clashed with `#term`; the xterm
  instance is `window._xterm`).

## UI style

Instrument-panel look inspired by hardware synth/audio gear: grey device frame, charcoal header with
numbered keys, OLED strip, orange (`.key.or`) and navy (`.key.nv`) keys, light/dark themes
(`localStorage.theme`). Inspired-by only: no third-party product names, logos or artwork,
except the ONU makers' logos in `src/logos.h` (the owner asked for them; OLED boot screen only).
Pages fit the viewport without scrolling on desktop (`section.fit`), except status pages. Mobile uses a
hamburger keypad menu (≤ 999 px).

## Working on the device

- `POST /api/exec` (`cmd`, optional `timeout`, `bg`) runs a shell command on the ONU and returns JSON.
- `GET /api/info` — status, including `button` line state (`released` / `pressed` / `unwired`).
- `POST /api/button` — `action=tap|factory|down|up` or `action=press&ms=N`. **`tap` reboots the ONU and
  `factory` wipes it: only with the user's explicit go-ahead.**
- Never enter the ONU root password or the web UI password on the user's behalf.
- Restore anything you change on the ONU for a test (keep a backup in `/tmp`).
