import os
import sys
import time

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from server import create_app  # noqa: E402

TOKEN = "test-token"
HDR = {"X-Api-Token": TOKEN}


@pytest.fixture
def ctx(tmp_path):
    alerts = []
    app = create_app({
        "API_TOKEN": TOKEN,
        "DB_PATH": str(tmp_path / "test.db"),
        "ALERT_HANDLERS": [alerts.append],
        "START_WATCHDOG": False,
        "DEVICE_TIMEOUT_S": 60,
    })
    return app, app.test_client(), alerts


def event(**kw):
    base = {"device_id": "motion-alarm-01", "event": "state_change", "from": "DISARMED",
            "to": "ARMING", "cause": "arm", "accel": 0.0, "gyro": 0.0, "alarm_count": 0,
            "ip": "192.168.1.77", "rssi": -55, "fw": "1.0.0"}
    base.update(kw)
    return base


def test_rejects_missing_or_wrong_token(ctx):
    _, client, _ = ctx
    assert client.post("/api/events", json=event()).status_code == 401
    assert client.post("/api/events", json=event(), headers={"X-Api-Token": "nope"}).status_code == 401


def test_rejects_bad_payload(ctx):
    _, client, _ = ctx
    assert client.post("/api/events", json={"hello": 1}, headers=HDR).status_code == 400


def test_state_change_updates_device(ctx):
    _, client, alerts = ctx
    assert client.post("/api/events", json=event(), headers=HDR).status_code == 200
    client.post("/api/events", json=event(**{"from": "CALIBRATING", "to": "ARMED", "cause": "calibration_done"}), headers=HDR)
    devices = client.get("/api/devices", headers=HDR).get_json()["devices"]
    assert devices[0]["state"] == "ARMED"
    assert devices[0]["ip"] == "192.168.1.77"
    assert devices[0]["online"] is True
    assert alerts == []


def test_heartbeat_keeps_state(ctx):
    _, client, _ = ctx
    client.post("/api/events", json=event(to="ARMED"), headers=HDR)
    client.post("/api/events", json=event(event="heartbeat", **{"from": "ARMED", "to": "ARMED"}), headers=HDR)
    assert client.get("/api/devices", headers=HDR).get_json()["devices"][0]["state"] == "ARMED"


def test_alarm_fires_alert(ctx):
    _, client, alerts = ctx
    client.post("/api/events", json=event(**{"from": "ARMED", "to": "ALARM", "cause": "motion",
                                             "accel": 0.21, "gyro": 18.5, "alarm_count": 1}), headers=HDR)
    assert len(alerts) == 1
    assert alerts[0]["kind"] == "alarm"
    assert "0.210 g" in alerts[0]["message"]
    events = client.get("/api/events", headers=HDR).get_json()["events"]
    assert events[0]["to_state"] == "ALARM"


def test_sensor_fault_fires_alert(ctx):
    _, client, alerts = ctx
    client.post("/api/events", json=event(event="sensor_fault", to="ARMED"), headers=HDR)
    assert alerts[0]["kind"] == "sensor_fault"


def test_offline_watchdog_and_recovery(ctx):
    app, client, alerts = ctx
    client.post("/api/events", json=event(to="ARMED"), headers=HDR)
    app.config["DEVICE_TIMEOUT_S"] = -1  # everything is "too old"
    app.check_offline()
    app.check_offline()  # only alerts once
    assert [a["kind"] for a in alerts] == ["offline"]
    app.config["DEVICE_TIMEOUT_S"] = 60
    client.post("/api/events", json=event(event="heartbeat", to="ARMED"), headers=HDR)
    assert [a["kind"] for a in alerts] == ["offline", "online"]


def test_broken_handler_does_not_block_others(tmp_path):
    seen = []

    def broken(_):
        raise RuntimeError("boom")

    app = create_app({"API_TOKEN": TOKEN, "DB_PATH": str(tmp_path / "t.db"),
                      "ALERT_HANDLERS": [broken, seen.append], "START_WATCHDOG": False})
    app.test_client().post("/api/events", json=event(to="ALARM"), headers=HDR)
    assert len(seen) == 1


def test_command_unknown_device(ctx):
    _, client, _ = ctx
    assert client.post("/api/devices/ghost/arm", headers=HDR).status_code == 404


def test_command_unreachable_device(ctx):
    _, client, _ = ctx
    client.post("/api/events", json=event(ip="127.0.0.1"), headers=HDR)
    app = ctx[0]
    app.config["DEVICE_HTTP_PORT"] = 9  # nothing listening
    start = time.time()
    r = client.post("/api/devices/motion-alarm-01/arm", headers=HDR)
    assert r.status_code == 502
    assert time.time() - start < 6


def test_dashboard_renders(ctx):
    _, client, _ = ctx
    client.post("/api/events", json=event(to="ALARM", accel=0.3), headers=HDR)
    html = client.get("/").get_data(as_text=True)
    assert "motion-alarm-01" in html and "ALARM" in html
