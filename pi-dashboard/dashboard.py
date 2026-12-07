#!/usr/bin/env python3
"""
Pi Dashboard — full-screen HDMI status display for the home-defense Pi.

Turns the Raspberry Pi into a standalone Linux appliance: attach an HDMI screen,
power it on, and it shows a live dashboard right on the console (framebuffer) —
no desktop, no X/Wayland. Light enough for an original Pi Zero.

It reads the output of the other tools in this repo when present:
  --known-file : pi-watchtower's known_devices.json  (device list)
  --logfile    : pi-watchtower's watchtower.log       (new-device alerts)
and degrades gracefully if they're missing.

Install:  sudo apt install python3-rich
Run:      python3 dashboard.py
Boot to it on HDMI: see dashboard.service + README.md

Text is kept ASCII-only so it renders on the bare Linux console font.
"""

import argparse
import json
import os
import socket
import subprocess
import time
from collections import deque
from datetime import datetime

try:
    from rich.align import Align
    from rich.console import Console
    from rich.layout import Layout
    from rich.live import Live
    from rich.panel import Panel
    from rich.table import Table
    from rich.text import Text
except ImportError:
    raise SystemExit("rich not installed. Run:  sudo apt install python3-rich")


# ---------- data gathering (all failure-tolerant) ----------

def read_known(path):
    try:
        with open(path) as f:
            return json.load(f)
    except Exception:
        return {}


def read_alerts(path, n=8):
    found = deque(maxlen=n)
    try:
        with open(path) as f:
            for line in f:
                if "NEW DEVICE" in line or "Device left" in line:
                    found.append(line.strip())
    except Exception:
        pass
    return list(found)


def cpu_temp_c():
    try:
        with open("/sys/class/thermal/thermal_zone0/temp") as f:
            return int(f.read()) / 1000.0
    except Exception:
        return None


def uptime_str():
    try:
        with open("/proc/uptime") as f:
            s = float(f.read().split()[0])
        return f"{int(s // 86400)}d {int(s % 86400 // 3600)}h {int(s % 3600 // 60)}m"
    except Exception:
        return "?"


def load_1m():
    try:
        return os.getloadavg()[0]
    except Exception:
        return 0.0


def mem_used_pct():
    try:
        info = {}
        with open("/proc/meminfo") as f:
            for line in f:
                parts = line.split()
                info[parts[0].rstrip(":")] = int(parts[1])
        total = info["MemTotal"]
        avail = info.get("MemAvailable", info.get("MemFree", 0))
        return 100.0 * (total - avail) / total if total else 0.0
    except Exception:
        return 0.0


def primary_ip():
    try:
        out = subprocess.run(["hostname", "-I"], capture_output=True, text=True, timeout=5).stdout.split()
        return out[0] if out else "?"
    except Exception:
        return "?"


def service_state(name):
    try:
        return subprocess.run(["systemctl", "is-active", name],
                              capture_output=True, text=True, timeout=5).stdout.strip() or "unknown"
    except Exception:
        return "unknown"


# ---------- rendering ----------

def render(cfg):
    known = read_known(cfg.known_file)
    alerts = read_alerts(cfg.logfile)

    unknown = sum(1 for i in known.values() if i.get("name", "(unknown)") == "(unknown)")

    layout = Layout()
    layout.split_column(
        Layout(name="header", size=3),
        Layout(name="body"),
        Layout(name="footer", size=3),
    )
    layout["body"].split_row(Layout(name="left", ratio=3), Layout(name="right", ratio=2))
    layout["right"].split_column(Layout(name="alerts"), Layout(name="system"))

    now = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    title = f"HOME NETWORK WATCH    {socket.gethostname()}    {now}"
    layout["header"].update(Panel(Align.center(Text(title, style="bold white")), style="blue"))

    # devices
    tbl = Table(expand=True, header_style="bold")
    tbl.add_column("Device")
    tbl.add_column("IP")
    tbl.add_column("MAC")
    tbl.add_column("Seen")
    for mac, info in sorted(known.items(), key=lambda kv: kv[1].get("ip", "")):
        name = info.get("name", "(unknown)")
        style = "red" if name == "(unknown)" else ""
        tbl.add_row(name, info.get("ip", "?"), mac, (info.get("last_seen", "") or "")[11:19], style=style)
    dev_title = f"Devices: {len(known)}" + (f"   ! {unknown} UNKNOWN" if unknown else "   all known")
    layout["left"].update(Panel(tbl, title=dev_title, border_style="red" if unknown else "green"))

    # alerts
    body = Text("\n".join(alerts)) if alerts else Text("no alerts logged", style="dim")
    layout["alerts"].update(Panel(body, title="Recent alerts", border_style="yellow"))

    # system
    t = cpu_temp_c()
    grid = Table.grid(expand=True)
    grid.add_column(justify="left")
    grid.add_column(justify="right")
    grid.add_row("IP address", primary_ip())
    grid.add_row("Uptime", uptime_str())
    grid.add_row("CPU temp", f"{t:.1f} C" if t is not None else "?")
    grid.add_row("Load (1m)", f"{load_1m():.2f}")
    grid.add_row("Mem used", f"{mem_used_pct():.0f}%")
    grid.add_row("Watchtower", service_state(cfg.watchtower_service))
    grid.add_row("Pi Link", service_state(cfg.pilink_service))
    layout["system"].update(Panel(grid, title="System", border_style="cyan"))

    layout["footer"].update(
        Panel(Align.center(Text(f"refresh {cfg.interval}s   -   Ctrl-C to quit", style="dim")), style="blue"))
    return layout


def main():
    ap = argparse.ArgumentParser(description="Pi Dashboard — HDMI network-watch display")
    ap.add_argument("--known-file", default="/opt/watchtower/known_devices.json")
    ap.add_argument("--logfile", default="/opt/watchtower/watchtower.log")
    ap.add_argument("--interval", type=int, default=3)
    ap.add_argument("--watchtower-service", default="watchtower")
    ap.add_argument("--pilink-service", default="pi_link_agent")
    cfg = ap.parse_args()

    console = Console()
    with Live(render(cfg), console=console, screen=True, refresh_per_second=4) as live:
        while True:
            time.sleep(cfg.interval)
            live.update(render(cfg))


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
