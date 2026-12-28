# OpenWrt Remote

ESP32-C3 Super Mini firmware that connects to the **serial console** of a VSOL V2802RH ONU running
[openwrt-rtkpon](https://github.com/AliLostInTheDark/openwrt-rtkpon), joins your Wi-Fi (UniFi or any
2.4 GHz WPA2/WPA3 network), and serves a web UI with:

| Page | What it does |
|------|--------------|
| **Dashboard** | ONU state (O1 to O7), RX/TX optical power in dBm, BOSA temperature, voltage and bias, OLT, ONU ID, FEC, MIB sync. Also lan1/lan2/pon0 link state, speed and traffic, plus model, firmware, uptime, load and memory. Refreshes every 15 s. |
| **PON / GPON** | Edit the ONU identity in `/etc/config/omci`: GPON serial, SLID/PLOAM password, LOID and LOID password, vendor ID, equipment ID, HW/SW versions, OLT profile and laser transmit. Apply (restart OMCI), re-register, and diagnostics (`gpon_health`, `gpon_log`, `omcictl`, OMCI VLAN). |
| **LAN ports** | Per-port status for lan1 (1G), lan2 (2.5G) and pon0. Enable or disable a port. Force speed (needs `ethtool`). Management IP of `br-lan`. |
| **Terminal** | A full web terminal (xterm.js) attached to the ONU console. |
| **Recovery** | Maintenance mode (no automatic console use). **Catch U-Boot**: reboots the ONU, or waits for you to power-cycle it, and hits Ctrl-C at the boot banner until the `U-Boot>` (or stock `9601D#`) prompt appears. One-click U-Boot commands. **XMODEM / XMODEM-1K / YMODEM** sends to `loadx` / `loady`, or to `rx` / `lrz` on Linux. |
| **Files** | Push a file into the ONU through the shell (e.g. a firmware image into `/tmp`). Pull any file back as a download (configs, logs, `sysupgrade -b` backup). |
| **LuCI** | **The real LuCI, tunnelled through the UART** (experimental and slow, see below). |
| **Tools** | Run any command, a UCI editor for any config, re-login, and reboot the ONU. |
| **Setup** | Wi-Fi, web login, ONU root password, UART pins and baud, OTA firmware update, factory reset. |

## How it works

```
 browser ──Wi-Fi──► ESP32-C3 ──UART 115200──► ONU serial console (ash shell as root)
```

The ESP logs in on the console by itself, using the ONU root password you set in Setup. On each new
session it installs a small helper script into the ONU's RAM (`/tmp/owr.sh`). Every dashboard or
settings action is an ordinary shell command (`ubus call omci.agent status`, `uci set omci.main.serial=…`).
Each command is wrapped in unique start/end markers, so its output can be cut cleanly out of the console
stream.

**LuCI over serial:** the browser's HTTP request is typed into the ONU as hex. There it is sent to
uhttpd with `nc 127.0.0.1 80`. The response is gzipped and printed back as base64 (via `ucode`) or hex
(via `hexdump`), and the ESP decodes it into flash and serves it. That makes 115200 baud about
8 KB/s of compressed data:

* The first LuCI visit takes about 30 to 60 s, because LuCI's JavaScript has to come over the wire.
  After that the `/luci-static/` files come from the ESP's flash cache, and pages load in a few seconds.
* Not supported: file uploads (sysupgrade, backup restore) and HTTPS.
* If uhttpd redirects HTTP to HTTPS, click **LuCI → Disable HTTPS redirect**.
* LuCI's live status pages poll constantly, so the console stays busy while they're open. Close them
  when you're done.

For everyday use, the Dashboard, PON and LAN pages are much faster than LuCI.

## U-Boot and XMODEM

1. **Recovery → reboot + catch** (or **arm**, then power-cycle the ONU). The remote switches to
   maintenance mode. When the boot banner appears, it sends Ctrl-C every 40 ms until it sees the
   `U-Boot>` prompt (`9601D#` in the stock U-Boot). The terminal on the same page is now the U-Boot console.
2. **XMODEM / YMODEM:** pick the protocol and the file, then click **send**. The receiver command
   (`loady` or `loadx`, editable, e.g. `loady 0x80000000`) is typed for you. Then the file is streamed
   from your browser through the ESP: it is never stored on the ESP, so size isn't limited. Expect
   about 10 KB/s.
3. Flash it yourself from the U-Boot prompt. The remote never runs `sf erase` / `sf write` on its own.
   Check `mtdparts` / `printenv` first.
4. **boot** (or **exit** maintenance and power-cycle) to get back to OpenWrt.

The same sender works from Linux if `lrzsz` is installed: set the receiver command to `lrz` or
`rx /tmp/file`. Without it, use **Files → push**, which writes through the shell with no extra
packages.

## Hardware

```
 VSOL V2802RH UART header           ESP32-C3 Super Mini
 ───────────────────────            ───────────────────
 TX  ─────────────────────────────► GPIO3  (RX)
 RX  ◄───────────────────────────── GPIO4  (TX)
 GND ────────────────────────────── GND
 3V3   (leave unconnected; power the ESP from USB or a 5 V supply)

 Reset button (optional)
 3.3 V pad ──────[ 330 Ω–1 kΩ ]─── GPIO5
 GND pad   (already common through the UART GND)
```

* **Reset button.** One of the button's pads sits at 3.3 V (the ONU's GPIO with its pull-up); the
  other is ground. Solder a wire from the 3.3 V pad to GPIO5, ideally through a 330 Ω–1 kΩ
  resistor. The ESP only pulls that line low (open drain) or lets it float, never drives it high,
  so the physical button keeps working. Recovery → *onu reset button*: **hold** (pressed while you
  hold the key, auto-release after 15 s), **tap** (OpenWrt reboots) and **7 s** (OpenWrt factory
  reset). The panel also shows whether the line is wired and whether someone presses the real
  button. Change or disable the GPIO in Setup.
* **Blue LED (GPIO8).** Off when idle; it flickers while the ESP talks to the ONU (like a USB
  stick), stays on while the ESP holds the reset button, and blinks slowly while the setup access
  point is up. It can be turned off in Setup.

* Both sides are **3.3 V** logic, so no level shifter is needed. Measure the ONU's TX pin first: it
  should idle at about 3.3 V. Never connect a 5 V UART.
* GPIO20/21 (the C3's UART0) are deliberately **not** used. The ROM bootloader prints its banner on
  GPIO21 at every reset, and that text would be typed into the ONU's shell.
* The pins can be changed in **Setup** (avoid GPIO 2, 8 and 9, which are strapping pins).
* Power: use the ESP's USB-C port or 5 V on its `5V` pin. The ONU's 3.3 V pad may not handle the
  C3's Wi-Fi current peaks (300 mA or more).
* Only one thing can drive the console at a time. Unplug your USB-UART adapter.

## Build and flash

Needs [PlatformIO](https://platformio.org/) (VS Code extension or CLI).

```sh
pio run -t upload        # build + flash over USB-C
pio device monitor       # debug log over USB (115200)
```

If uploading fails: hold **BOOT**, tap **RESET**, release BOOT, then upload again.

### Updates over Wi-Fi (settings are kept)

All settings (Wi-Fi, passwords, ONU login, pins) live in the NVS partition. An update only rewrites
the inactive app slot and then switches to it, so nothing is lost. If the new image fails to
validate, the old one keeps running.

* **From the browser:** Setup → Firmware update, then pick `.pio/build/esp32c3/firmware.bin`.
  `firmware.factory.bin` is refused, because it is meant for USB flashing at address 0.
* **From PlatformIO:** set your web UI password in `--auth=` under `[env:ota]` in `platformio.ini`.
  If `openwrt-remote.local` doesn't resolve on your PC, set `upload_port` to the remote's IP. Then
  run `pio run -e ota -t upload`.
* A normal USB upload (`pio run -t upload`) keeps settings too. Only **Erase Flash** wipes them. For
  that case, use **Setup → export settings** and **import settings** afterwards.

The web UI is in `web/index.html`. A build step gzips it into `src/web_ui.h` automatically.

## First-time setup

1. Power the ESP. With no Wi-Fi configured it opens an access point called **`OpenWrtRemote-XXXX`**,
   password **`openwrt123`**.
2. Connect to it. A captive portal should pop up; if not, open `http://192.168.4.1/`.
3. In **Setup**: scan, pick your UniFi SSID, and enter the Wi-Fi password. Set a **web UI password**
   (the terminal is a root shell) and the **ONU root password**. Click **Save**.
4. The ESP restarts and joins your Wi-Fi. Open `http://openwrt-remote.local/` or the IP your UniFi
   controller shows.

If the Wi-Fi is unreachable for 60 s, the setup AP comes back. It keeps trying your network every
30 s and turns itself off again once connected.

**Factory reset:** hold the **BOOT** button for 8 seconds while the ESP is running.

### UniFi tips

* The C3 is 2.4 GHz only. Make sure the SSID broadcasts on 2.4 GHz.
* "WPA3 only" works, but "WPA2/WPA3" mixed mode is the safest choice.
* Many C3 Super Mini boards have a weak antenna design and only associate with reduced TX power.
  That option is on by default (Setup → *Reduced TX power*). Turn it off if the signal is too weak.

## Notes and troubleshooting

* **Reversed TX/RX detection:** the ESP can route its UART to any pin, so swapped wires don't
  need resoldering.
  * *Passive check:* when nothing drives RX, the ESP briefly releases its TX pin. If the ONU is
    holding that pin high, its TX is wired to our TX, and the link shows as `tx/rx reversed?`.
  * *Active check:* it presses Enter on the normal pins. If nothing answers, it tries again with the
    pins swapped at the weakest drive strength (about 5 mA), so a wrong guess can't fight the ONU's
    output with real current.
  * If the ONU only answers on swapped pins, it's reversed. With **auto-fix reversed TX/RX**
    (Setup, on by default) the pins are swapped in software and saved, and a banner tells you.
    Otherwise use **detect wiring** or **swap tx/rx**.
  * This runs automatically when the link looks reversed or silent, but never in maintenance mode,
    because Enter repeats the last U-Boot command.
  * A 330 Ω to 1 kΩ series resistor on each signal wire is a good idea anyway.
* **UART link detection:** the header LED **uart** shows one of four states:
  * `ok`: data is coming from the ONU.
  * `silent`: the line is driven but nothing has been heard. TX/RX may be swapped, or the ONU is
    idle; **test link** presses Enter and shows the answer.
  * `garbled`: many unreadable bytes, so probably the wrong baud rate.
  * `unplugged`: no signal on RX. When idle, the remote briefly switches its RX pin to pull-down.
    A connected, powered ONU keeps its TX line high, while an open wire falls low. Jobs fail
    immediately with a clear message instead of timing out.

* **Console state "no response":** check the wiring (TX↔RX swapped?), the baud rate, and that
  nothing else is attached to the console.
* **"login failed":** set the correct ONU root password in Setup. A password-less root works too.
* While the ONU boots (U-Boot or kernel messages), the ESP waits about 90 s before it sends anything.
  If it ever finds the ONU stopped at the U-Boot prompt (`U-Boot>` or `9601D#`), it types `boot`.
* Kernel messages are silenced on the console after login (`dmesg -n 1`), so they can't corrupt
  transfers. Turn this off in Setup if you want them in the terminal.
* While you type in the Terminal, background dashboard polling pauses for 20 s, so it doesn't type into
  your session. Explicit actions (button clicks, LuCI) still run. Avoid them while `vi` or `top` is open.
* Field names on the dashboard come from `ubus call omci.agent status` and
  `ubus call xpon.public status`, the same sources LuCI's GPON page uses. Everything they return is
  listed under *Dashboard → All raw status fields*.

## Project layout

```
platformio.ini        board: esp32-c3-devkitm-1 (Super Mini), Arduino core 3 (pioarduino)
src/main.cpp          setup/loop, factory-reset button
src/settings.*        NVS-stored configuration
src/wifi_mgr.*        station + setup AP + captive DNS + mDNS
src/console.*         UART owner task: login, helper install, framed command jobs, terminal bridge
src/proxy.*           LuCI-over-serial tunnel + flash cache, file pull
src/xfer.*            XMODEM / XMODEM-1K / YMODEM sender fed by a WebSocket
src/web.*             HTTP API, WebSocket terminal, OTA
src/util.*            JSON/URL/hex/base64 helpers
web/index.html        the single-page UI (embedded at build time)
tools/embed_web.py    gzips the UI into src/web_ui.h
```
