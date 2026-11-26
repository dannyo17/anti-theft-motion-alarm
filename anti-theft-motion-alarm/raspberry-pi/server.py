"""
Raspberry Pi alert server for the Anti-Theft Motion Alarm.

- Receives JSON events from the ESP32-C3 over WiFi (POST /api/events)
- Stores every event in SQLite and tracks each device's latest state
- Fires alert handlers when a device enters ALARM, reports a sensor fault,
  or stops sending heartbeats (offline watchdog)
- Can arm/disarm the ESP32 remotely (it proxies to the device's HTTP server)
- Serves a small dashboard at http://<pi-ip>:5000/

Configuration via environment variables (see README):
  API_TOKEN, DB_PATH, ALERT_SOUND_CMD, ALERT_WEBHOOK_URL, DEVICE_TIMEOUT_S, PORT
"""

from __future__ import annotations

import json
import logging
import os
import shlex
import sqlite3
import subprocess
import threading
import time
import urllib.error
import urllib.request
from datetime import datetime, timezone
from typing import Callable

from flask import Flask, abort, g, jsonify, redirect, render_template_string, request, url_for

log = logging.getLogger("alarm-server")

SCHEMA = """
CREATE TABLE IF NOT EXISTS devices (
    device_id   TEXT PRIMARY KEY,
    ip          TEXT,
    state       TEXT,
    alarm_count INTEGER DEFAULT 0,
    rssi        INTEGER,
    firmware    TEXT,
    last_seen   REAL
);
CREATE TABLE IF NOT EXISTS events (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    device_id   TEXT NOT NULL,
    event       TEXT NOT NULL,
    from_state  TEXT,
    to_state    TEXT,
    cause       TEXT,
    accel       REAL,
    gyro        REAL,
    received_at REAL NOT NULL,
    payload     TEXT
);
CREATE INDEX IF NOT EXISTS idx_events_time ON events(received_at);
"""

AlertHandler = Callable[[dict], None]


# --------------------------------------------------------------------------- alert handlers
def console_handler(alert: dict) -> None:
    log.warning("ALERT [%s] %s: %s", alert["device_id"], alert["kind"], alert["message"])


def make_sound_handler(cmd: str) -> AlertHandler:
    """Run a shell command (e.g. 'aplay /home/pi/siren.wav') without blocking."""

    def handler(alert: dict) -> None:
        try:
            subprocess.Popen(shlex.split(cmd), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        except OSError as exc:
            log.error("sound command failed: %s", exc)

    return handler


def make_webhook_handler(url: str) -> AlertHandler:
    """POST the alert as JSON (works with ntfy.sh, Discord/Slack-compatible relays, etc.)."""

    def send(alert: dict) -> None:
        body = json.dumps(
            {"content": f"🚨 {alert['device_id']}: {alert['message']}", **alert}
        ).encode()
        req = urllib.request.Request(url, data=body, headers={"Content-Type": "application/json"})
        try:
            urllib.request.urlopen(req, timeout=5).close()
        except (urllib.error.URLError, OSError) as exc:
            log.error("webhook failed: %s", exc)

    return lambda alert: threading.Thread(target=send, args=(alert,), daemon=True).start()


def handlers_from_env() -> list[AlertHandler]:
    handlers: list[AlertHandler] = [console_handler]
    if cmd := os.environ.get("ALERT_SOUND_CMD"):
        handlers.append(make_sound_handler(cmd))
    if url := os.environ.get("ALERT_WEBHOOK_URL"):
        handlers.append(make_webhook_handler(url))
    return handlers


# --------------------------------------------------------------------------- app
def create_app(config: dict | None = None) -> Flask:
    app = Flask(__name__)
    app.config.update(
        API_TOKEN=os.environ.get("API_TOKEN", "change-me-to-a-long-random-string"),
        DB_PATH=os.environ.get("DB_PATH", os.path.join(os.path.dirname(__file__), "alarm.db")),
        DEVICE_TIMEOUT_S=float(os.environ.get("DEVICE_TIMEOUT_S", "180")),
        DEVICE_HTTP_PORT=int(os.environ.get("DEVICE_HTTP_PORT", "80")),
        ALERT_HANDLERS=None,
        START_WATCHDOG=True,
    )
    if config:
        app.config.update(config)
    if app.config["ALERT_HANDLERS"] is None:
        app.config["ALERT_HANDLERS"] = handlers_from_env()

    with sqlite3.connect(app.config["DB_PATH"]) as conn:
        conn.executescript(SCHEMA)

    offline_flagged: set[str] = set()

    # ----------------------------------------------------------------- helpers
    def db() -> sqlite3.Connection:
        if "db" not in g:
            g.db = sqlite3.connect(app.config["DB_PATH"])
            g.db.row_factory = sqlite3.Row
        return g.db

    @app.teardown_appcontext
    def close_db(_exc):
        conn = g.pop("db", None)
        if conn is not None:
            conn.close()

    def fire_alert(device_id: str, kind: str, message: str, extra: dict | None = None) -> None:
        alert = {
            "device_id": device_id,
            "kind": kind,
            "message": message,
            "time": datetime.now(timezone.utc).isoformat(timespec="seconds"),
            **(extra or {}),
        }
        for handler in app.config["ALERT_HANDLERS"]:
            try:
                handler(alert)
            except Exception:  # one broken handler must not stop the others
                log.exception("alert handler failed")

    def require_token() -> None:
        if request.headers.get("X-Api-Token") != app.config["API_TOKEN"]:
            abort(401)

    def send_device_command(device_id: str, command: str) -> tuple[dict, int]:
        if command not in ("arm", "disarm", "status"):
            return {"error": "unknown command"}, 400
        row = db().execute("SELECT ip FROM devices WHERE device_id = ?", (device_id,)).fetchone()
        if row is None or not row["ip"]:
            return {"error": "unknown device"}, 404

        url = f"http://{row['ip']}:{app.config['DEVICE_HTTP_PORT']}/{command}"
        req = urllib.request.Request(
            url,
            method="GET" if command == "status" else "POST",
            headers={"X-Api-Token": app.config["API_TOKEN"]},
            data=None if command == "status" else b"",
        )
        try:
            with urllib.request.urlopen(req, timeout=4) as resp:
                result = json.loads(resp.read() or b"{}")
        except (urllib.error.URLError, OSError, ValueError) as exc:
            return {"error": f"device unreachable: {exc}"}, 502

        if "state" in result:
            db().execute("UPDATE devices SET state = ? WHERE device_id = ?", (result["state"], device_id))
            db().commit()
        return result, 200

    # ----------------------------------------------------------------- API
    @app.post("/api/events")
    def receive_event():
        require_token()
        data = request.get_json(silent=True)
        if not isinstance(data, dict) or not data.get("device_id") or not data.get("event"):
            return jsonify(error="device_id and event are required"), 400

        device_id = str(data["device_id"])[:64]
        event = str(data["event"])[:32]
        now = time.time()
        state = data.get("to") or None
        ip = data.get("ip") or request.remote_addr

        conn = db()
        conn.execute(
            "INSERT INTO events (device_id, event, from_state, to_state, cause, accel, gyro, received_at, payload)"
            " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
            (device_id, event, data.get("from"), state, data.get("cause"),
             data.get("accel"), data.get("gyro"), now, json.dumps(data)),
        )
        conn.execute(
            """INSERT INTO devices (device_id, ip, state, alarm_count, rssi, firmware, last_seen)
               VALUES (?, ?, ?, ?, ?, ?, ?)
               ON CONFLICT(device_id) DO UPDATE SET
                 ip = excluded.ip,
                 state = COALESCE(excluded.state, devices.state),
                 alarm_count = COALESCE(excluded.alarm_count, devices.alarm_count),
                 rssi = COALESCE(excluded.rssi, devices.rssi),
                 firmware = COALESCE(excluded.firmware, devices.firmware),
                 last_seen = excluded.last_seen""",
            (device_id, ip, state, data.get("alarm_count"), data.get("rssi"), data.get("fw"), now),
        )
        conn.commit()

        if device_id in offline_flagged:
            offline_flagged.discard(device_id)
            fire_alert(device_id, "online", "device is back online")

        if event == "state_change" and state == "ALARM":
            cause = data.get("cause", "motion")
            fire_alert(
                device_id,
                "alarm",
                f"MOTION ALARM ({cause}) - accel {data.get('accel', 0):.3f} g, gyro {data.get('gyro', 0):.1f} deg/s",
                {"accel": data.get("accel"), "gyro": data.get("gyro"), "cause": cause},
            )
        elif event == "sensor_fault":
            fire_alert(device_id, "sensor_fault", "accelerometer stopped responding (possible tampering)")

        return jsonify(ok=True)

    @app.get("/api/devices")
    def list_devices():
        require_token()
        return jsonify(devices=[_device_dict(r, app) for r in db().execute("SELECT * FROM devices")])

    @app.get("/api/events")
    def list_events():
        require_token()
        limit = min(int(request.args.get("limit", 50)), 500)
        rows = db().execute("SELECT * FROM events ORDER BY id DESC LIMIT ?", (limit,)).fetchall()
        return jsonify(events=[{k: r[k] for k in r.keys() if k != "payload"} for r in rows])

    @app.post("/api/devices/<device_id>/<command>")
    def device_command(device_id: str, command: str):
        require_token()
        body, status = send_device_command(device_id, command)
        return jsonify(body), status

    # ----------------------------------------------------------------- dashboard (LAN only)
    @app.get("/")
    def dashboard():
        devices = [_device_dict(r, app) for r in db().execute("SELECT * FROM devices ORDER BY device_id")]
        events = db().execute("SELECT * FROM events ORDER BY id DESC LIMIT 25").fetchall()
        return render_template_string(DASHBOARD_HTML, devices=devices, events=events, fmt=_fmt_time)

    @app.post("/ui/devices/<device_id>/<command>")
    def ui_command(device_id: str, command: str):
        send_device_command(device_id, command)
        return redirect(url_for("dashboard"))

    # ----------------------------------------------------------------- offline watchdog
    def check_offline() -> None:
        cutoff = time.time() - app.config["DEVICE_TIMEOUT_S"]
        with sqlite3.connect(app.config["DB_PATH"]) as conn:
            rows = conn.execute("SELECT device_id, state FROM devices WHERE last_seen < ?", (cutoff,)).fetchall()
        for device_id, state in rows:
            if device_id not in offline_flagged:
                offline_flagged.add(device_id)
                fire_alert(device_id, "offline", f"no heartbeat for {app.config['DEVICE_TIMEOUT_S']:.0f}s "
                                                 f"(last state {state}) - power cut or out of WiFi range?")

    app.check_offline = check_offline  # exposed for tests

    if app.config["START_WATCHDOG"]:
        def watchdog_loop():
            while True:
                time.sleep(30)
                try:
                    check_offline()
                except Exception:
                    log.exception("watchdog error")

        threading.Thread(target=watchdog_loop, daemon=True).start()

    return app


def _device_dict(row: sqlite3.Row, app: Flask) -> dict:
    d = dict(row)
    d["online"] = (time.time() - (d["last_seen"] or 0)) < app.config["DEVICE_TIMEOUT_S"]
    return d


def _fmt_time(ts: float | None) -> str:
    return datetime.fromtimestamp(ts).strftime("%Y-%m-%d %H:%M:%S") if ts else "-"


DASHBOARD_HTML = """<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<meta http-equiv="refresh" content="5"><title>Motion Alarm</title>
<style>
 body{font-family:system-ui,sans-serif;max-width:900px;margin:2rem auto;padding:0 1rem;color:#222}
 table{border-collapse:collapse;width:100%;margin-bottom:2rem} th,td{padding:.4rem .6rem;border-bottom:1px solid #ddd;text-align:left;font-size:.9rem}
 .st{font-weight:600;padding:.15rem .5rem;border-radius:4px}
 .ALARM{background:#d32f2f;color:#fff}.ARMED{background:#2e7d32;color:#fff}.DISARMED{background:#9e9e9e;color:#fff}
 .ARMING,.CALIBRATING{background:#f9a825}.off{color:#d32f2f}
 form{display:inline} button{padding:.3rem .8rem;margin-right:.3rem;cursor:pointer}
</style></head><body>
<h1>Anti-Theft Motion Alarm</h1>
<h2>Devices</h2>
<table><tr><th>Device</th><th>State</th><th>Alarms</th><th>Last seen</th><th>IP / RSSI</th><th></th></tr>
{% for d in devices %}
<tr><td>{{ d.device_id }}</td>
<td><span class="st {{ d.state }}">{{ d.state or '?' }}</span>{% if not d.online %} <span class="off">OFFLINE</span>{% endif %}</td>
<td>{{ d.alarm_count or 0 }}</td><td>{{ fmt(d.last_seen) }}</td><td>{{ d.ip }} / {{ d.rssi }} dBm</td>
<td><form method="post" action="/ui/devices/{{ d.device_id }}/arm"><button>Arm</button></form>
<form method="post" action="/ui/devices/{{ d.device_id }}/disarm"><button>Disarm</button></form></td></tr>
{% else %}<tr><td colspan="6">No devices have reported yet.</td></tr>{% endfor %}
</table>
<h2>Recent events</h2>
<table><tr><th>Time</th><th>Device</th><th>Event</th><th>Transition</th><th>Cause</th><th>Accel (g)</th><th>Gyro (dps)</th></tr>
{% for e in events %}
<tr><td>{{ fmt(e.received_at) }}</td><td>{{ e.device_id }}</td><td>{{ e.event }}</td>
<td>{% if e.from_state %}{{ e.from_state }} → {{ e.to_state }}{% endif %}</td><td>{{ e.cause or '' }}</td>
<td>{{ '%.3f'|format(e.accel) if e.accel is not none else '' }}</td><td>{{ '%.1f'|format(e.gyro) if e.gyro is not none else '' }}</td></tr>
{% endfor %}
</table></body></html>"""


if __name__ == "__main__":
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    application = create_app()
    if application.config["API_TOKEN"] == "change-me-to-a-long-random-string":
        log.warning("API_TOKEN is the default value - set it in the environment!")
    application.run(host="0.0.0.0", port=int(os.environ.get("PORT", "5000")))
