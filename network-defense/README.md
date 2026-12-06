# Home Network Defense Kit

A small, layered setup for **watching and protecting a network you own**. Nothing
here attacks anything — each piece passively watches and alerts you when
something looks wrong.

| Layer | Hardware | What it catches |
|-------|----------|-----------------|
| **WiFi Sentry** | ESP32 | Deauth/disassoc floods, rogue/evil-twin APs spoofing your SSID |
| **Watchtower** | Raspberry Pi | Unknown devices joining your LAN (push to your phone) |
| **Deep IDS** *(step 2)* | Spare PC | Full intrusion detection on traffic (Suricata/Zeek) — not built yet |

> ⚖️ Use only on networks you own or are authorized to administer. These tools
> listen to your own airspace / LAN and report — that's legal and sensible home
> defense. Pointing them at networks you don't control is not.

---

## 1. WiFi Sentry (ESP32)

Flashable firmware in [`esp32-wifi-sentry/wifi_sentry.ino`](esp32-wifi-sentry/wifi_sentry.ino).
Listens on 2.4 GHz and raises an alarm (Serial + LED + optional buzzer) on deauth
floods and on any AP broadcasting your SSID from an unexpected MAC.

**Flash it:**
1. Arduino IDE → install the **esp32** boards package (Boards Manager).
2. Open `wifi_sentry.ino`, select your ESP32 board + port.
3. Set `HOME_SSID` to your Wi-Fi name. Leave `KNOWN_BSSIDS` empty for now.
4. Upload, then open Serial Monitor @ **115200 baud**. It runs in **LEARN MODE**
   and prints your router's BSSID line(s), pre-formatted:
   ```
   { 0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33 },   // <- your AP for MyWiFi
   ```
5. Paste those into `KNOWN_BSSIDS`, re-upload. It's now in **GUARD MODE**.

Optional: wire an active buzzer to a GPIO and set `BUZZER_PIN`; set `HOME_CHANNEL`
to your router's channel for the tightest deauth coverage.

*Note:* the ESP32 radio is 2.4 GHz only, and it sniffs rather than connects — so
it runs standalone. (Phone alerts from the ESP32 would need a second always-on
radio; the Pi below already covers phone push, so pair them.)

---

## 2. Watchtower (Raspberry Pi)

LAN monitor in [`pi-watchtower/watchtower.py`](pi-watchtower/watchtower.py).
Scans your subnet on an interval and alerts you when an unrecognized device
appears.

```bash
sudo apt install arp-scan
# 1) learn what's currently on your network as "known"
sudo python3 watchtower.py --interface eth0 --learn
# (optional) edit known_devices.json to name your devices
# 2) monitor, pushing new-device alerts to your phone
sudo python3 watchtower.py --interface eth0 --ntfy-topic pick-a-long-secret-string
```

**Phone push (free):** install the **ntfy** app (iOS/Android), subscribe to the
exact topic string you used, done. Anyone who knows the topic can read it, so
make it long and random. You can also `--webhook https://…` to post alerts to
Home Assistant / Discord / your own endpoint instead.

**Run it 24/7:** see [`pi-watchtower/watchtower.service`](pi-watchtower/watchtower.service)
for a systemd unit (enable with `systemctl enable --now watchtower`).

Flags: `--interval` (seconds), `--alert-on-leave N` (also warn when a known
device is gone for N scans), `--known-file`, `--logfile`.

---

## 3. Deep IDS (spare PC) — step 2, not built yet

The PC is where a real IDS lives — **Suricata** or **Zeek** doing deep packet
inspection on your traffic. The one decision needed first is *placement*: how the
PC gets to see the traffic —
- **Easiest:** monitor just the PC's own traffic / run it as your Pi-hole+IDS box.
- **Fuller:** a mirror/SPAN port on a managed switch feeding the PC.
- **Most coverage:** PC as the gateway between modem and router (inline).

Tell me which fits your setup and I'll build that layer — ruleset, alerting
wired into the same ntfy topic as Watchtower, and a systemd service.

---

*These files are a standalone project dropped into this working directory. They
are **not** part of the pi-platform-docs content and nothing here has been
committed. Happy to move them into their own repo whenever you want.*
