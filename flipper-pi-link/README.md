# Pi Link — Flipper Zero ⇄ Raspberry Pi Zero over GPIO

A custom Flipper Zero app plus a Pi-side agent that let the two talk over a
UART serial link on the GPIO header. The Flipper is the **handheld UI + radios**;
the Pi Zero is the **Linux brain** (run heavier tools on it and drive/read them
from the Flipper's screen and buttons).

```
   ┌─────────────┐   UART 115200 8N1 (3.3V)   ┌──────────────────┐
   │ Flipper Zero│  ───────── TX/RX ───────── │ Raspberry Pi Zero│
   │  "Pi Link"  │  ───────── GND  ────────── │  pi_link_agent.py│
   │   app (UI)  │                            │   (Linux brain)  │
   └─────────────┘                            └──────────────────┘
```

## ⚡ Wiring (do this with both devices powered OFF)

Both sides use **3.3 V logic**, so they connect directly — **no level shifter**.
UART is a cross-over: each device's **TX** goes to the other's **RX**.

| Flipper Zero pin | Signal | → wire to → | Pi Zero pin | Signal |
|---|---|---|---|---|
| **13** | TX (USART1 PB6) | ──────► | **10** | RXD (GPIO15) |
| **14** | RX (USART1 PB7) | ◄────── | **8**  | TXD (GPIO14) |
| **8** (or 11/18) | GND | ─────── | **6** | GND |

```
 Flipper                         Pi Zero (40-pin header)
 pin13 TX ─────────────────────► pin10 RXD (GPIO15)
 pin14 RX ◄───────────────────── pin8  TXD (GPIO14)
 pin8  GND ────────────────────── pin6  GND
```

**Rules that keep the hardware safe:**
- **Three wires only: TX, RX, GND.** A common ground is required.
- **Do NOT tie the power rails together.** Power the Flipper from its battery/USB
  and the Pi Zero from its own micro-USB. (Flipper's 3V3 pin 9 is current-limited
  and the docs advise against powering devices from it; its 5V pin 1 is off by
  default, needs external USB power, and tops out at 1.2 A — a Pi Zero's current
  spikes make this a bad idea. Separate power is simplest and safest.)
- If no data flows after setup, **swap Flipper pins 13↔14** — TX/RX labelling
  varies between sources, so this is the normal first troubleshooting step.

## 🧠 Pi Zero: enable the UART

```bash
sudo raspi-config        # Interface Options -> Serial Port
#   "login shell over serial?"  -> No
#   "serial port hardware enabled?" -> Yes
```
On a **Pi Zero W** also free the good UART from Bluetooth: add `dtoverlay=disable-bt`
to `/boot/firmware/config.txt` (older images: `/boot/config.txt`) and reboot.
The link then lives at `/dev/serial0`.

```bash
sudo apt install python3-serial arp-scan
python3 pi-agent/pi_link_agent.py --interface wlan0
```
Run it in the `dialout` group (or with `sudo`) so it can open the port. A
`systemd` unit like Watchtower's makes it start at boot.

## 📟 Flipper: build & flash the app

Uses **ufbt** (micro Flipper Build Tool):
```bash
python3 -m pip install --upgrade ufbt
cd flipper-app
ufbt            # builds dist/pi_link.fap
ufbt launch     # builds, uploads to a USB-connected Flipper, and runs it
```
Or copy `dist/pi_link.fap` to the SD card under `apps/GPIO/` and launch it from
**Apps → GPIO → Pi Link**.

## 🎛️ Using it

The Flipper screen shows `rx:` byte count, a `STATUS` header from the Pi, and a
small scrolling log. Buttons send commands:

| Button | Sends | Pi agent replies |
|---|---|---|
| OK | `CMD scan` | runs `arp-scan`, returns `STATUS devices=N` |
| Up | `CMD status` | `STATUS pi ok` |
| Down | `CMD devices` | device count |
| Back | — | exits the app |

The protocol is plain newline-terminated text (see the top of
`pi-agent/pi_link_agent.py`), so it's trivial to add your own commands — e.g.
have the Pi push a `STATUS` line whenever Watchtower sees a new device, turning
the Flipper into a pocket alarm panel for your network.

## Sources
- Flipper GPIO/UART pinout & 5V rail: <https://docs.flipper.net/gpio-and-modules>,
  dev-board UART on pins 13/14: <https://docs.flipper.net/development/hardware/devboard-stlinkv3>
- Serial API modeled on the firmware's `uart_echo` app and
  <https://developer.flipper.net/flipperzero/doxygen/furi__hal__serial_8h.html>
