// AntiTheftAlarm.ino
// Anti-Theft Motion Alarm - ESP32-C3 + MPU6050 + Raspberry Pi
//
// - Samples the MPU6050 at 100 Hz
// - Armed/disarmed state machine (see AlarmStateMachine.h)
// - Bias-corrected, filtered, adaptive-threshold motion detection (MotionDetector.h)
// - Local siren on a buzzer + WiFi alerts to a Raspberry Pi (Notifier.h)
// - Arm/disarm from a button, the serial monitor, or the Pi (HTTP)
//
// Serial commands (115200 baud): a=arm  d=disarm  s=status
//                                l=toggle CSV sensor log  b=toggle baseline/filtered detector

#include <Arduino.h>
#include <WebServer.h>
#include <WiFi.h>
#include <Wire.h>

#include "AlarmStateMachine.h"
#include "Buzzer.h"
#include "MotionDetector.h"
#include "Mpu6050.h"
#include "Notifier.h"
#include "config.h"

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Copy secrets.h.example to secrets.h and fill in your WiFi + Pi details"
#endif

// ---------------------------------------------------------------------------
static Mpu6050 imu(MPU6050_ADDR);
static MotionDetector detector;
static AlarmStateMachine alarmSm(StateMachineConfig{EXIT_DELAY_MS, ALARM_DURATION_MS});
static Buzzer buzzer(PIN_BUZZER, BUZZER_PASSIVE, SIREN_FREQ_LOW, SIREN_FREQ_HIGH);
static Notifier notifier;
static WebServer server(HTTP_PORT);

static const uint32_t SAMPLE_PERIOD_US = 1000000UL / SAMPLE_RATE_HZ;
static uint32_t lastSampleUs = 0;
static uint32_t lastHeartbeatMs = 0;
static uint32_t lastWifiLogMs = 0;
static uint16_t imuErrors = 0;
static bool imuOk = false;
static bool csvLogging = false;
static bool baselineMode = false;
static bool wifiWasConnected = false;

// Button debounce
static bool btnStable = HIGH, btnLastRead = HIGH;
static uint32_t btnChangedMs = 0;

// ---------------------------------------------------------------------------
static void queueEvent(const char* event, AlarmState from, AlarmState to, const char* cause) {
  AlertMessage m{};
  strlcpy(m.event, event, sizeof(m.event));
  strlcpy(m.fromState, AlarmStateMachine::stateName(from), sizeof(m.fromState));
  strlcpy(m.toState, AlarmStateMachine::stateName(to), sizeof(m.toState));
  strlcpy(m.cause, cause, sizeof(m.cause));
  m.accel = detector.accelMetric();
  m.gyro = detector.gyroMetric();
  m.accelThr = detector.accelThreshold();
  m.gyroThr = detector.gyroThreshold();
  m.alarmCount = alarmSm.alarmCount();
  m.uptimeMs = millis();
  if (!notifier.send(m)) Serial.println("[NET] notify queue full, event dropped");
}

static void onTransition(AlarmState from, AlarmState to, AlarmEvent cause, void*) {
  Serial.printf("[SM] %s -> %s (%s)\n", AlarmStateMachine::stateName(from),
                AlarmStateMachine::stateName(to), AlarmStateMachine::eventName(cause));

  if (from == AlarmState::Alarm) buzzer.stop();

  switch (to) {
    case AlarmState::Disarmed:
      buzzer.chirp(2);
      break;
    case AlarmState::Arming:
      buzzer.chirp(1);
      break;
    case AlarmState::Calibrating:
      detector.beginCalibration();
      break;
    case AlarmState::Armed:
      Serial.printf("[CAL] bias a=(%.3f %.3f %.3f)g g=(%.2f %.2f %.2f)dps\n",
                    detector.bias()[0], detector.bias()[1], detector.bias()[2],
                    detector.bias()[3], detector.bias()[4], detector.bias()[5]);
      Serial.printf("[CAL] noise a=%.4fg g=%.3fdps -> thr a=%.4fg g=%.2fdps\n",
                    detector.accelNoiseSigma(), detector.gyroNoiseSigma(),
                    detector.accelThreshold(), detector.gyroThreshold());
      if (!alarmSm.isRearming()) buzzer.chirp(3, 40, 60);
      break;
    case AlarmState::Alarm:
      buzzer.siren();
      break;
  }

  queueEvent("state_change", from, to, AlarmStateMachine::eventName(cause));
}

// ---------------------------------------------------------------------------
static void updateStatusLed(uint32_t now) {
  bool on = false;
  switch (alarmSm.state()) {
    case AlarmState::Disarmed: on = false; break;
    case AlarmState::Arming: on = (now / 500) % 2; break;     // slow blink
    case AlarmState::Calibrating: on = (now / 100) % 2; break; // fast blink
    case AlarmState::Armed: on = (now % 2000) < 50; break;    // short heartbeat flash
    case AlarmState::Alarm: on = (now / 60) % 2; break;       // strobe
  }
  digitalWrite(PIN_STATUS_LED, on ? HIGH : LOW);
}

static void applyDetectorMode() {
  DetectorConfig cfg;
  if (baselineMode) {
    cfg.useCalibration = false;
    cfg.useFilter = false;
  }
  detector.setConfig(cfg);
  Serial.printf("[DET] detector mode: %s\n", baselineMode ? "BASELINE (raw threshold)" : "FILTERED");
  // Re-learn thresholds if currently armed
  if (alarmSm.state() == AlarmState::Armed || alarmSm.state() == AlarmState::Calibrating) {
    detector.beginCalibration();
  }
}

static void printStatus() {
  Serial.printf("[STATUS] state=%s alarms=%lu imu=%s wifi=%s ip=%s rssi=%d mode=%s sent=%lu failed=%lu\n",
                AlarmStateMachine::stateName(alarmSm.state()), (unsigned long)alarmSm.alarmCount(),
                imuOk ? "ok" : "FAULT", WiFi.status() == WL_CONNECTED ? "up" : "down",
                WiFi.localIP().toString().c_str(), WiFi.RSSI(), baselineMode ? "baseline" : "filtered",
                (unsigned long)notifier.sentCount(), (unsigned long)notifier.failedCount());
  Serial.printf("[STATUS] accel=%.4f/%.4f g  gyro=%.2f/%.2f dps  counter=%u\n", detector.accelMetric(),
                detector.accelThreshold(), detector.gyroMetric(), detector.gyroThreshold(),
                detector.counter());
}

// ---------------------------------------------------------------------------
// Input handling
static void handleButton(uint32_t now) {
  const bool reading = digitalRead(PIN_ARM_BUTTON);
  if (reading != btnLastRead) {
    btnLastRead = reading;
    btnChangedMs = now;
  }
  if ((now - btnChangedMs) > BUTTON_DEBOUNCE_MS && reading != btnStable) {
    btnStable = reading;
    if (btnStable == LOW) {  // pressed
      if (alarmSm.state() != AlarmState::Disarmed && !ALLOW_BUTTON_DISARM) {
        Serial.println("[BTN] disarm via button is disabled");
        return;
      }
      alarmSm.handle(AlarmEvent::Toggle, now);
    }
  }
}

static void handleSerial(uint32_t now) {
  while (Serial.available()) {
    switch (Serial.read()) {
      case 'a': alarmSm.handle(AlarmEvent::Arm, now); break;
      case 'd': alarmSm.handle(AlarmEvent::Disarm, now); break;
      case 's': printStatus(); break;
      case 'l':
        csvLogging = !csvLogging;
        if (csvLogging) Serial.println("t_ms,state,accel,accel_thr,gyro,gyro_thr,counter,motion");
        break;
      case 'b':
        baselineMode = !baselineMode;
        applyDetectorMode();
        break;
      default: break;
    }
  }
}

// ---------------------------------------------------------------------------
// HTTP command server (the Pi calls these)
static bool authorized() {
  if (server.header("X-Api-Token") == API_TOKEN) return true;
  server.send(401, "application/json", "{\"error\":\"unauthorized\"}");
  return false;
}

static void sendState() {
  char body[256];
  snprintf(body, sizeof(body),
           "{\"device_id\":\"%s\",\"state\":\"%s\",\"alarm_count\":%lu,\"imu_ok\":%s,"
           "\"mode\":\"%s\",\"uptime_ms\":%lu}",
           DEVICE_ID, AlarmStateMachine::stateName(alarmSm.state()),
           (unsigned long)alarmSm.alarmCount(), imuOk ? "true" : "false",
           baselineMode ? "baseline" : "filtered", (unsigned long)millis());
  server.send(200, "application/json", body);
}

static void setupServer() {
  static const char* headerKeys[] = {"X-Api-Token"};
  server.collectHeaders(headerKeys, 1);

  server.on("/status", HTTP_GET, [] {
    if (authorized()) sendState();
  });
  server.on("/arm", HTTP_POST, [] {
    if (!authorized()) return;
    alarmSm.handle(AlarmEvent::Arm, millis());
    sendState();
  });
  server.on("/disarm", HTTP_POST, [] {
    if (!authorized()) return;
    alarmSm.handle(AlarmEvent::Disarm, millis());
    sendState();
  });
  server.onNotFound([] { server.send(404, "application/json", "{\"error\":\"not found\"}"); });
  server.begin();
}

// ---------------------------------------------------------------------------
static void sampleImu(uint32_t now) {
  ImuSample s;
  if (!imu.read(s)) {
    if (++imuErrors == 10) {
      imuOk = false;
      Serial.println("[IMU] read failures - sensor fault");
      queueEvent("sensor_fault", alarmSm.state(), alarmSm.state(), "i2c_error");
      // A cut sensor wire while armed is treated as tampering
      alarmSm.handle(AlarmEvent::Motion, now);
    }
    if (imuErrors % 100 == 0) imuOk = imu.begin(Wire);  // try to recover
    return;
  }
  imuErrors = 0;
  imuOk = true;

  const AlarmState st = alarmSm.state();
  if (st != AlarmState::Calibrating && st != AlarmState::Armed) return;

  const bool motion = detector.update(s);

  if (csvLogging) {
    Serial.printf("%lu,%s,%.4f,%.4f,%.3f,%.3f,%u,%d\n", (unsigned long)now,
                  AlarmStateMachine::stateName(st), detector.accelMetric(), detector.accelThreshold(),
                  detector.gyroMetric(), detector.gyroThreshold(), detector.counter(), motion);
  }

  if (st == AlarmState::Calibrating) {
    if (detector.phase() == MotionDetector::Phase::Ready) {
      alarmSm.handle(AlarmEvent::CalibrationDone, now);
    } else if (detector.phase() == MotionDetector::Phase::Unstable) {
      Serial.println("[CAL] device moving during calibration");
      alarmSm.handle(AlarmEvent::CalibrationUnstable, now);
    }
  } else if (motion) {
    Serial.printf("[DET] MOTION accel=%.4fg gyro=%.2fdps\n", detector.accelMetric(), detector.gyroMetric());
    alarmSm.handle(AlarmEvent::Motion, now);
  }
}

static void maintainWifi(uint32_t now) {
  const bool connected = WiFi.status() == WL_CONNECTED;
  if (connected && !wifiWasConnected) {
    Serial.printf("[NET] WiFi connected, IP %s, RSSI %d dBm\n", WiFi.localIP().toString().c_str(),
                  WiFi.RSSI());
  } else if (!connected && (now - lastWifiLogMs) > 10000) {
    lastWifiLogMs = now;
    Serial.println("[NET] WiFi not connected (alarm still works locally)");
  }
  wifiWasConnected = connected;
}

// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.printf("\n=== Anti-Theft Motion Alarm v%s (%s) ===\n", FIRMWARE_VERSION, DEVICE_ID);

  pinMode(PIN_STATUS_LED, OUTPUT);
  pinMode(PIN_ARM_BUTTON, INPUT_PULLUP);
  buzzer.begin();

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(I2C_CLOCK_HZ);
  imuOk = imu.begin(Wire);
  Serial.printf("[IMU] MPU6050 %s (WHO_AM_I=0x%02X)\n", imuOk ? "ok" : "NOT FOUND", imu.whoAmI());

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
#if WIFI_REDUCE_TX_POWER
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
#endif

  notifier.begin(PI_HOST, PI_PORT, API_TOKEN, DEVICE_ID);
  setupServer();

  alarmSm.setCallback(onTransition);
  applyDetectorMode();

  queueEvent("boot", AlarmState::Disarmed, AlarmState::Disarmed, "power_on");
  buzzer.chirp(1, 30, 0);
  lastSampleUs = micros();
}

void loop() {
  const uint32_t now = millis();

  // Fixed-rate sampling
  const uint32_t sinceUs = micros() - lastSampleUs;
  if (sinceUs >= SAMPLE_PERIOD_US) {
    // If something stalled the loop, resync instead of bursting catch-up reads
    lastSampleUs = (sinceUs > 10 * SAMPLE_PERIOD_US) ? micros() : lastSampleUs + SAMPLE_PERIOD_US;
    sampleImu(now);
  }

  handleButton(now);
  handleSerial(now);
  server.handleClient();
  alarmSm.tick(now);
  buzzer.update(now);
  updateStatusLed(now);
  maintainWifi(now);

  if (now - lastHeartbeatMs >= HEARTBEAT_INTERVAL_MS) {
    lastHeartbeatMs = now;
    queueEvent("heartbeat", alarmSm.state(), alarmSm.state(), "periodic");
  }
}
