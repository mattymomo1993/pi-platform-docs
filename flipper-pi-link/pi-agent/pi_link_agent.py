#!/usr/bin/env python3
"""
Pi Link agent — Raspberry Pi Zero side of the Flipper <-> Pi UART link.

Listens on the Pi's GPIO UART (/dev/serial0, 115200 8N1), answers the Flipper
app's commands, and pushes status lines back for the Flipper to display.

Protocol (plain text, newline-terminated, both directions):
    Flipper -> Pi :  HELLO ...            (sent once at app start)
                     CMD scan             (OK button)
                     CMD status           (Up button)
                     CMD devices          (Down button)
    Pi -> Flipper :  STATUS <text>        (updates the Flipper header line)
                     <any other text>     (scrolls in the Flipper log)

Wiring: Flipper pin 13 (TX) -> Pi pin 10 (RXD/GPIO15),
        Flipper pin 14 (RX) <- Pi pin 8  (TXD/GPIO14),
        common GND (Flipper pin 8/11/18 <-> Pi pin 6). Power each separately.

Setup on the Pi:
    sudo raspi-config  ->  Interface Options  ->  Serial Port
        login shell over serial? NO      serial hardware enabled? YES
    (Pi Zero W: also add 'dtoverlay=disable-bt' to /boot/firmware/config.txt
     so the full UART is on GPIO14/15, then reboot.)
    sudo apt install python3-serial arp-scan
    # run in the 'dialout' group or with sudo so it can open the port:
    python3 pi_link_agent.py --interface wlan0
"""

import argparse
import re
import subprocess
import time

try:
    import serial  # pyserial
except ImportError:
    raise SystemExit("pyserial not installed. Run:  sudo apt install python3-serial")

MAC_RE = re.compile(r"([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}")


def count_devices(interface):
    """Return how many devices answer ARP on the LAN, or -1 on failure."""
    try:
        out = subprocess.run(
            ["arp-scan", "--localnet", "--interface", interface, "--retry=2"],
            capture_output=True, text=True, timeout=90,
        ).stdout
    except FileNotFoundError:
        return -1
    except subprocess.SubprocessError:
        return -1
    return len({m.group(0).lower() for m in MAC_RE.finditer(out)})


def main():
    ap = argparse.ArgumentParser(description="Flipper <-> Pi Zero UART agent")
    ap.add_argument("--port", default="/dev/serial0")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--interface", default="wlan0", help="LAN interface for device scans")
    ap.add_argument("--heartbeat", type=int, default=10, help="seconds between STATUS pings")
    cfg = ap.parse_args()

    ser = serial.Serial(cfg.port, cfg.baud, timeout=1)
    print(f"listening on {cfg.port} @ {cfg.baud}")
    ser.write(b"STATUS pi ready\n")

    last_beat = 0.0
    while True:
        try:
            raw = ser.readline()
        except serial.SerialException as e:
            print(f"serial error: {e}")
            time.sleep(1)
            continue

        line = raw.decode(errors="ignore").strip()
        if line:
            print(f"<- {line}")
            if line.startswith("CMD"):
                cmd = line[3:].strip()
                if cmd in ("scan", "devices"):
                    ser.write(b"scanning LAN...\n")
                    n = count_devices(cfg.interface)
                    if n < 0:
                        ser.write(b"STATUS scan failed\n")
                    else:
                        ser.write(f"STATUS devices={n}\n".encode())
                elif cmd == "status":
                    ser.write(b"STATUS pi ok\n")
                else:
                    ser.write(f"unknown cmd: {cmd}\n".encode())
            elif line.startswith("HELLO"):
                ser.write(b"STATUS pi linked\n")

        now = time.time()
        if now - last_beat >= cfg.heartbeat:
            last_beat = now
            ser.write(b"STATUS pi alive\n")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nstopped.")
