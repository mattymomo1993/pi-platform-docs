#!/usr/bin/env python3
"""
Watchtower — home-network device monitor (DEFENSIVE)
----------------------------------------------------
Scans the LAN you're on at a set interval and alerts you the moment a device
you haven't seen before joins. Optional push to your phone via ntfy.sh, or to
any webhook (Home Assistant, Discord, Slack, your own endpoint).

It only looks at your own network and only reports what's connected — it does
not attack, scan the internet, or touch anything outside your subnet.

Use on networks you own or administer.

Requires `arp-scan`:   sudo apt install arp-scan
Run as root (arp-scan needs raw sockets):
    sudo python3 watchtower.py --interface eth0 --learn        # 1) learn current devices
    sudo python3 watchtower.py --interface eth0 \
         --ntfy-topic my-secret-topic-name                     # 2) then monitor
"""

import argparse
import json
import os
import re
import subprocess
import sys
import time
import urllib.request
from datetime import datetime

MAC_RE = re.compile(r"^([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}$")
IP_RE = re.compile(r"^\d{1,3}(\.\d{1,3}){3}$")


def now() -> str:
    return datetime.now().isoformat(timespec="seconds")


def scan(interface):
    """Return {mac: ip} for every device currently answering ARP on the subnet."""
    cmd = ["arp-scan", "--localnet", "--retry=2"]
    if interface:
        cmd += ["--interface", interface]
    try:
        out = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    except FileNotFoundError:
        sys.exit("arp-scan not found. Install it with:  sudo apt install arp-scan")
    devices = {}
    for line in out.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 2 and IP_RE.match(parts[0]) and MAC_RE.match(parts[1]):
            devices[parts[1].lower()] = parts[0]
    return devices


def load_known(path):
    if os.path.exists(path):
        try:
            with open(path) as f:
                return json.load(f)
        except (OSError, ValueError):
            print(f"warning: could not read {path}, starting fresh")
    return {}


def save_known(path, data):
    tmp = path + ".tmp"
    with open(tmp, "w") as f:
        json.dump(data, f, indent=2, sort_keys=True)
    os.replace(tmp, path)


def notify(cfg, title, message):
    line = f"[{now()}] {title}: {message}"
    print(line, flush=True)
    try:
        with open(cfg.logfile, "a") as f:
            f.write(line + "\n")
    except OSError as e:
        print(f"  (logfile write failed: {e})")

    if cfg.ntfy_topic:
        url = f"{cfg.ntfy_server.rstrip('/')}/{cfg.ntfy_topic}"
        try:
            req = urllib.request.Request(
                url,
                data=message.encode(),
                headers={"Title": title, "Priority": "high", "Tags": "rotating_light"},
            )
            urllib.request.urlopen(req, timeout=10)
        except Exception as e:
            print(f"  (ntfy push failed: {e})")

    if cfg.webhook:
        try:
            req = urllib.request.Request(
                cfg.webhook,
                data=json.dumps({"title": title, "message": message}).encode(),
                headers={"Content-Type": "application/json"},
            )
            urllib.request.urlopen(req, timeout=10)
        except Exception as e:
            print(f"  (webhook failed: {e})")


def main():
    ap = argparse.ArgumentParser(description="Watchtower — LAN new-device monitor")
    ap.add_argument("--interface", default=None, help="network interface, e.g. eth0 or wlan0")
    ap.add_argument("--interval", type=int, default=60, help="seconds between scans (default 60)")
    ap.add_argument("--known-file", default="known_devices.json")
    ap.add_argument("--logfile", default="watchtower.log")
    ap.add_argument("--learn", action="store_true",
                    help="add everything currently online to the known list, then exit")
    ap.add_argument("--alert-on-leave", type=int, default=0, metavar="N",
                    help="also alert when a known device is missing for N consecutive scans (0=off)")
    ap.add_argument("--ntfy-topic", default=None,
                    help="ntfy.sh topic for phone push (pick a long, secret string)")
    ap.add_argument("--ntfy-server", default="https://ntfy.sh")
    ap.add_argument("--webhook", default=None, help="POST {title,message} JSON here on each alert")
    cfg = ap.parse_args()

    if hasattr(os, "geteuid") and os.geteuid() != 0:
        print("note: arp-scan normally needs root — if scans come back empty, re-run with sudo.\n")

    known = load_known(cfg.known_file)

    if cfg.learn:
        seen = scan(cfg.interface)
        for mac, ip in seen.items():
            known.setdefault(mac, {
                "name": "(learned)", "ip": ip,
                "first_seen": now(), "last_seen": now(), "missed": 0,
            })
        save_known(cfg.known_file, known)
        print(f"Learned {len(seen)} device(s) into {cfg.known_file}.")
        print("Open that file and give them friendly names if you like, then run without --learn.")
        return

    notify(cfg, "Watchtower started",
           f"monitoring every {cfg.interval}s · {len(known)} known device(s)")

    while True:
        try:
            seen = scan(cfg.interface)
        except Exception as e:
            print(f"[{now()}] scan error: {e}")
            time.sleep(cfg.interval)
            continue

        for mac, ip in seen.items():
            if mac not in known:
                notify(cfg, "NEW DEVICE on your network",
                       f"unknown device {mac} joined at {ip}")
                known[mac] = {"name": "(unknown)", "ip": ip,
                              "first_seen": now(), "last_seen": now(), "missed": 0}
            else:
                known[mac]["last_seen"] = now()
                known[mac]["ip"] = ip
                known[mac]["missed"] = 0

        if cfg.alert_on_leave > 0:
            for mac, info in known.items():
                if mac not in seen:
                    info["missed"] = info.get("missed", 0) + 1
                    if info["missed"] == cfg.alert_on_leave:
                        notify(cfg, "Device left",
                               f"{info.get('name', mac)} ({mac}) hasn't answered for "
                               f"{cfg.alert_on_leave} scans")

        save_known(cfg.known_file, known)
        time.sleep(cfg.interval)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nstopped.")
