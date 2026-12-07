# Pi Dashboard — standalone HDMI network-watch screen

Turns the Raspberry Pi into a self-contained Linux appliance: plug in **HDMI +
power** and it boots straight to a full-screen live dashboard — devices on your
network, recent new-device alerts, and system vitals. No desktop, no mouse; it
draws right on the HDMI console, so it's light enough for an original Pi Zero.

It's the **screen** for the rest of the kit: it reads
[`pi-watchtower`](../network-defense/pi-watchtower/)'s `known_devices.json` and
`watchtower.log`. Run Watchtower (and optionally the Pi Link agent) alongside it.

```
┌───────────────────────────────────────────────────────────┐
│ HOME NETWORK WATCH      pizero      2026-12-07 10:42:05     │
├──────────────────────────────────┬────────────────────────┤
│ Devices: 7   all known            │ Recent alerts          │
│ router     192.168.1.1   aa:..:01 │ (none logged)          │
│ phone      192.168.1.22  aa:..:07 ├────────────────────────┤
│ laptop     192.168.1.31  aa:..:0b │ System                 │
│ ...                               │ IP        192.168.1.40 │
│                                   │ Uptime    3d 1h 9m     │
│                                   │ CPU temp  41.2 C       │
│                                   │ Watchtower active      │
└──────────────────────────────────┴────────────────────────┘
```
(An **unknown** device turns its row red and flips the Devices panel border to red.)

## Install

```bash
sudo apt install python3-rich
python3 dashboard.py            # try it in a terminal first (Ctrl-C to quit)
```

If your Watchtower files live elsewhere, point at them:
```bash
python3 dashboard.py --known-file /path/known_devices.json --logfile /path/watchtower.log
```

## Boot straight to it on the HDMI screen

```bash
sudo mkdir -p /opt/pi-dashboard
sudo cp dashboard.py /opt/pi-dashboard/
sudo cp dashboard.service /etc/systemd/system/
sudo systemctl disable --now getty@tty1     # hand the HDMI console to the dashboard
sudo systemctl daemon-reload
sudo systemctl enable --now dashboard
```

**If the monitor stays blank on a headless boot** (Pi doesn't detect HDMI unless
it's plugged in at power-on), force it in `/boot/firmware/config.txt` (older
images: `/boot/config.txt`):
```
hdmi_force_hotplug=1
# optional, if the mode is wrong:
# hdmi_group=1
# hdmi_mode=16        # 1080p60
```

To get a normal login shell back:
```bash
sudo systemctl disable --now dashboard && sudo systemctl enable --now getty@tty1
```

## Notes & upgrade path

- Text is ASCII; the panel borders use box-drawing chars that the default Pi
  console font renders fine. If borders look odd on your display, tell me and
  I'll switch to pure-ASCII boxes.
- **Want a graphical (browser) dashboard instead?** On a stronger box — Pi Zero
  **2 W**, a full Pi, or your spare PC — I can serve a local web page and launch
  **Chromium in `--kiosk` mode** full-screen on HDMI for a prettier, mouse-free
  display with graphs. Just ask and I'll build that variant.
