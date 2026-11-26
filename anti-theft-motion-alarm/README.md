# Anti-Theft Motion Alarm

An embedded anti-theft alarm built on an **ESP32-C3** and an **MPU6050** accelerometer/gyroscope. When armed, it detects when someone moves or picks up the object it's attached to, sounds a local siren, and sends a WiFi alert to a **Raspberry Pi** that logs events, sends notifications, and can arm or disarm the device remotely.

The core engineering problem is **telling real movement apart from noise**: sensor offsets, table knocks, door slams, and vibration. The detector combines bias correction, calibration, low-pass filtering, adaptive thresholds, and a persistence check so that brief knocks are ignored while real handling is still caught within about 150–300 ms.

**Stack:** ESP32-C3 · Arduino IDE · C++ · MPU6050 (I2C) · FreeRTOS · Raspberry Pi · Python/Flask · SQLite · WiFi/HTTP

```
 ┌──────────────── ESP32-C3 ────────────────┐            ┌────────── Raspberry Pi ──────────┐
 │ MPU6050 ─I2C─▶ MotionDetector (100 Hz)   │  HTTP POST │ server.py (Flask)                │
 │                    │ motion               │  JSON      │  • SQLite event log              │
 │ Button ─▶ AlarmStateMachine ─▶ Buzzer/LED│ ─────────▶ │  • alerts: console/sound/webhook │
 │                    │ transitions          │            │  • offline watchdog              │
 │            Notifier task (FreeRTOS queue)│ ◀───────── │  • dashboard + arm/disarm        │
 │            WebServer  /arm /disarm       │  HTTP POST │                                  │
 └──────────────────────────────────────────┘            └──────────────────────────────────┘
```

## Features

- **Armed/disarmed state machine** with exit delay, automatic calibration, alarm timeout, and automatic re-arming
- **Motion detection pipeline:** bias correction, EMA low-pass filter, adaptive (noise-based) thresholds, and a leaky persistence counter
- **Tamper handling:** if the sensor stops responding while armed, that counts as an alarm. If the device is still moving after an alarm times out, it re-alarms instead of quietly re-arming.
- **Non-blocking WiFi alerts:** a separate FreeRTOS task sends events with retries and backoff, so network delays never interrupt 100 Hz sampling. The alarm still works locally if WiFi is down.
- **Remote control:** the Pi can arm or disarm the ESP32 and check its status over token-authenticated HTTP
- **Pi server:** SQLite event history, a live dashboard, sound and webhook (e.g. ntfy.sh) alerts, and an offline alert when heartbeats stop
- **A/B test mode:** switch between the naive *baseline* detector and the *filtered* detector at runtime to measure the false-alarm reduction
- **Tested:** host-side C++ unit tests for the detector and state machine using a simulated IMU, plus pytest for the server

## Repository layout

```
firmware/AntiTheftAlarm/     Arduino sketch (open AntiTheftAlarm.ino in Arduino IDE)
  AntiTheftAlarm.ino           main loop, glue, serial + HTTP commands
  MotionDetector.h/.cpp        detection pipeline (hardware-independent)
  AlarmStateMachine.h/.cpp     state machine (hardware-independent)
  Mpu6050.h/.cpp               register-level MPU6050 driver
  Notifier.h/.cpp              WiFi alert task (FreeRTOS queue + HTTPClient)
  Buzzer.h/.cpp                non-blocking chirp/siren patterns
  config.h                     pins and tunables
  secrets.h.example            WiFi + Pi settings template
firmware/test/               host-side unit tests (make)
raspberry-pi/                Flask alert server, tests, systemd unit
tools/                       trial analysis + device simulator
docs/wiring.md               wiring and parts list
```

## How detection works

Every 10 ms (100 Hz), the firmware runs each sample through these steps:

1. **Bias correction:** subtract each axis's at-rest mean, measured during calibration. This removes sensor offsets (such as the gyro zero-rate offset of a few deg/s) and gravity, so *tilting* the object registers as movement.
2. **Magnitude:** compute `|Δaccel|` in g and `|Δgyro|` in deg/s.
3. **Low-pass filter:** apply an exponential moving average (α = 0.2) to smooth out sensor noise and short spikes.
4. **Adaptive threshold:** `max(floor, 5 × σ_noise)`, where σ is measured during calibration. A noisy sensor gets a higher threshold, and a quiet one stays sensitive.
5. **Persistence:** a leaky counter must reach 15 samples above the threshold (about 150 ms of sustained movement) before motion is confirmed. A knock rings for well under that time, so it never gets there.

If the device moves during calibration (σ too high), the calibration is rejected and repeated.

The **baseline** mode (serial command `b`) turns off steps 1, 3, 4, and 5. It assumes the sensor is perfectly flat and fires on the first sample over a fixed threshold, which is how a naive detector behaves.

## State machine

| State | Behaviour | Leaves on |
|---|---|---|
| `DISARMED` | idle, no detection | arm → `ARMING` |
| `ARMING` | exit delay (10 s), slow LED blink | timeout → `CALIBRATING` |
| `CALIBRATING` | learns bias + noise (2 s), fast blink | ok → `ARMED`; unstable → retry (or `ALARM` if re-arming after an alarm) |
| `ARMED` | detecting | motion → `ALARM` |
| `ALARM` | siren + WiFi alert | timeout (30 s) → `CALIBRATING`; disarm → `DISARMED` |

A disarm moves the device to `DISARMED` from any state. Arm and disarm can come from the button, the serial monitor, or the Pi.

## Getting started

### 1. Hardware
See [docs/wiring.md](docs/wiring.md). In short: MPU6050 SDA→GPIO8, SCL→GPIO9, buzzer→GPIO4, button→GPIO3, LED→GPIO5.

### 2. Firmware (Arduino IDE)
1. Install the **esp32 by Espressif** board package (Boards Manager) and choose **ESP32C3 Dev Module**. Turn on **USB CDC On Boot** so the serial monitor works over the C3's native USB.
2. Copy `firmware/AntiTheftAlarm/secrets.h.example` to `secrets.h` and fill in your WiFi details, the Pi's IP address, and an API token.
3. Open `AntiTheftAlarm.ino`, then upload. No external libraries are needed.
4. Open the Serial Monitor at 115200 baud.

Serial commands: `a` arm · `d` disarm · `s` status · `l` stream CSV sensor data · `b` toggle baseline/filtered detector

### 3. Raspberry Pi
```bash
cd raspberry-pi
python3 -m venv .venv && . .venv/bin/activate
pip install -r requirements.txt
export API_TOKEN="same-token-as-secrets.h"
export ALERT_SOUND_CMD="aplay /home/pi/siren.wav"           # optional
export ALERT_WEBHOOK_URL="https://ntfy.sh/your-private-topic" # optional, phone push
python server.py
```
Open `http://<pi-ip>:5000/` for the dashboard. To run the server on boot, see `alarm-server.service`.

To try the server without hardware: `python3 tools/simulate_device.py --token "$API_TOKEN"`

### API

All `/api/*` endpoints require the `X-Api-Token` header.

| Method | Path | |
|---|---|---|
| POST | `/api/events` | device → Pi event (state change, heartbeat, sensor fault) |
| GET | `/api/devices` | latest state for each device + online status |
| GET | `/api/events?limit=50` | recent event history |
| POST | `/api/devices/<id>/arm` · `/disarm` · `/status` | remote control (forwarded to the ESP32) |

## Testing

```bash
cd firmware/test && make                 # detector + state machine (simulated IMU)
cd raspberry-pi && python -m pytest -q   # server
```

The firmware tests use a simulated MPU6050 with realistic offsets and noise. They check that 10 minutes stationary produces no alarms, that 50 simulated knocks of 0.08–0.28 g trip the baseline detector but not the filtered one, that pickups are detected within 300 ms, that a slow tilt is detected, that calibration rejects a moving device, and that the state machine handles every transition, including `millis()` rollover.

### Measuring false alarms on real hardware
1. Arm the device and use `b` to choose the detector mode.
2. For each trial, apply a scenario. Non-events include a table knock, a door slam nearby, a phone vibrating next to it, and a footstep on the floor. Real events include picking it up, sliding it, and tilting it.
3. Record each result in a copy of `tools/trials_template.csv`.
4. Run `python3 tools/analyze_trials.py trials.csv` to get the false-alarm rate, detection rate, and reduction for each detector.

## Limitations and possible improvements
- With `ALLOW_BUTTON_DISARM 1`, anyone with physical access can disarm the alarm. Set it to `0` to allow remote disarm only, or add a keypad or RFID.
- Device ↔ Pi traffic is plain HTTP with a shared token, which is fine on a home LAN. For anything more, use HTTPS or MQTT over TLS.
- The dashboard's buttons are unauthenticated, so keep the Pi on a trusted network.
- Possible next steps: a battery with deep sleep using the MPU6050 motion interrupt for wake-up, and escalating alerts (warning chirp, then full siren).

## License
MIT
