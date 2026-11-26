#!/usr/bin/env python3
"""
Pretend to be the ESP32 so you can test the Raspberry Pi server without hardware.

    python3 tools/simulate_device.py --host 127.0.0.1 --port 5000 --token change-me-to-a-long-random-string

Sends: boot -> arming -> calibrating -> armed -> heartbeat -> ALARM -> disarmed
"""

import argparse
import json
import time
import urllib.request

SEQUENCE = [
    ("boot", "DISARMED", "DISARMED", "power_on", 0.0, 0.0),
    ("state_change", "DISARMED", "ARMING", "arm", 0.0, 0.0),
    ("state_change", "ARMING", "CALIBRATING", "timeout", 0.0, 0.0),
    ("state_change", "CALIBRATING", "ARMED", "calibration_done", 0.004, 0.3),
    ("heartbeat", "ARMED", "ARMED", "periodic", 0.005, 0.2),
    ("state_change", "ARMED", "ALARM", "motion", 0.187, 21.4),
    ("state_change", "ALARM", "DISARMED", "disarm", 0.02, 1.1),
]


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=5000)
    ap.add_argument("--token", default="change-me-to-a-long-random-string")
    ap.add_argument("--device", default="sim-alarm-01")
    ap.add_argument("--delay", type=float, default=1.5)
    args = ap.parse_args()

    url = f"http://{args.host}:{args.port}/api/events"
    alarms = 0
    for i, (event, frm, to, cause, accel, gyro) in enumerate(SEQUENCE):
        alarms += to == "ALARM"
        body = {"device_id": args.device, "event": event, "from": frm, "to": to, "cause": cause,
                "accel": accel, "gyro": gyro, "accel_thr": 0.03, "gyro_thr": 3.0,
                "alarm_count": alarms, "uptime_ms": i * 1500, "rssi": -58, "ip": "127.0.0.1", "fw": "sim"}
        req = urllib.request.Request(url, data=json.dumps(body).encode(),
                                     headers={"Content-Type": "application/json", "X-Api-Token": args.token})
        with urllib.request.urlopen(req, timeout=5) as resp:
            print(f"{event:<13} {frm:>11} -> {to:<11} HTTP {resp.status}")
        time.sleep(args.delay)


if __name__ == "__main__":
    main()
