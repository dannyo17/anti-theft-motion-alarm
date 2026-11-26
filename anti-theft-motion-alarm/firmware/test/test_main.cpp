// Host-side unit tests for the hardware-independent firmware logic.
// Build & run:  cd firmware/test && make
//
// Uses a simulated MPU6050 (gravity + per-axis bias + Gaussian noise) to check
// that the filtered detector ignores vibrations but catches real movement,
// and that the state machine follows the documented transitions.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../AntiTheftAlarm/AlarmStateMachine.h"
#include "../AntiTheftAlarm/MotionDetector.h"

static int failures = 0, checks = 0;
#define CHECK(cond)                                                     \
  do {                                                                  \
    checks++;                                                           \
    if (!(cond)) {                                                      \
      failures++;                                                       \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);     \
    }                                                                   \
  } while (0)

// ------------------------------------------------------------------ simulator
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed) {}
  double uniform() {
    s = s * 6364136223846793005ULL + 1442695040888963407ULL;
    return ((s >> 11) + 0.5) * (1.0 / 9007199254740992.0);
  }
  double gauss() {  // Box-Muller
    return std::sqrt(-2.0 * std::log(uniform())) * std::cos(2 * M_PI * uniform());
  }
};

// Realistic-ish MPU6050 at rest: slight mounting tilt, accel offset, gyro zero-rate offset
struct SimImu {
  Rng rng;
  float accelNoise = 0.004f;  // g RMS per axis
  float gyroNoise = 0.08f;    // dps RMS per axis
  float tilt = 0.03f;         // ~1.7 deg mounting tilt
  float aOff[3] = {0.012f, -0.018f, 0.025f};
  float gOff[3] = {1.6f, -2.1f, 0.9f};

  explicit SimImu(uint64_t seed) : rng(seed) {}

  ImuSample rest() {
    ImuSample s;
    s.ax = std::sin(tilt) + aOff[0] + accelNoise * rng.gauss();
    s.ay = aOff[1] + accelNoise * rng.gauss();
    s.az = std::cos(tilt) + aOff[2] + accelNoise * rng.gauss();
    s.gx = gOff[0] + gyroNoise * rng.gauss();
    s.gy = gOff[1] + gyroNoise * rng.gauss();
    s.gz = gOff[2] + gyroNoise * rng.gauss();
    return s;
  }
};

static void calibrate(MotionDetector& d, SimImu& imu) {
  d.beginCalibration();
  for (int i = 0; i < 400 && d.phase() == MotionDetector::Phase::Calibrating; i++) d.update(imu.rest());
}

// Returns true if motion was ever confirmed while feeding n samples
template <typename Gen>
static bool run(MotionDetector& d, int n, Gen gen) {
  bool any = false;
  for (int i = 0; i < n; i++) any |= d.update(gen(i));
  return any;
}

// A knock on the table / door slam: decaying 30 Hz ringing, ~80 ms
static ImuSample knock(SimImu& imu, int i, float amp) {
  ImuSample s = imu.rest();
  const float t = i / 100.0f;
  const float env = amp * std::exp(-t / 0.025f);
  s.az += env * std::sin(2 * M_PI * 30 * t);
  s.ax += 0.5f * env * std::cos(2 * M_PI * 30 * t);
  return s;
}

// Someone picks the object up: lift + rotation over ~1 s
static ImuSample pickup(SimImu& imu, int i) {
  ImuSample s = imu.rest();
  const float t = i / 100.0f;
  const float angle = 0.35f * std::min(1.0f, t);  // tilt to ~20 deg
  s.ax += std::sin(angle);
  s.az += std::cos(angle) - 1.0f + 0.15f * std::sin(2 * M_PI * 2 * t);  // lift bob
  s.gy += (t < 1.0f) ? 20.0f : 2.0f;                                      // rotation rate
  return s;
}

static DetectorConfig baselineCfg() {
  DetectorConfig c;
  c.useCalibration = false;
  c.useFilter = false;
  return c;
}

// ------------------------------------------------------------------ detector tests
static void test_calibration_learns_bias() {
  std::printf("calibration learns bias and thresholds\n");
  SimImu imu(1);
  MotionDetector d;
  calibrate(d, imu);
  CHECK(d.phase() == MotionDetector::Phase::Ready);
  CHECK(std::fabs(d.bias()[3] - 1.6f) < 0.05f);
  CHECK(std::fabs(d.bias()[4] + 2.1f) < 0.05f);
  CHECK(std::fabs(d.bias()[2] - (std::cos(0.03f) + 0.025f)) < 0.005f);
  CHECK(d.accelThreshold() >= 0.03f);
  CHECK(d.gyroThreshold() >= 3.0f);
}

static void test_calibration_rejects_movement() {
  std::printf("calibration rejects a moving device\n");
  SimImu imu(2);
  MotionDetector d;
  d.beginCalibration();
  for (int i = 0; i < 200; i++) d.update(pickup(imu, i));
  CHECK(d.phase() == MotionDetector::Phase::Unstable);
}

static void test_stationary_no_false_alarm() {
  std::printf("stationary for 10 minutes: no false alarm\n");
  SimImu imu(3);
  MotionDetector d;
  calibrate(d, imu);
  CHECK(!run(d, 60000, [&](int) { return imu.rest(); }));
}

static void test_knocks_rejected_by_filter() {
  std::printf("knocks/vibration: filtered detector ignores, baseline trips\n");
  int filteredTrips = 0, baselineTrips = 0;
  const int trials = 50;
  for (int t = 0; t < trials; t++) {
    SimImu imu(100 + t);
    const float amp = 0.08f + 0.004f * t;  // 0.08 .. 0.28 g knocks

    MotionDetector f;
    calibrate(f, imu);
    if (run(f, 100, [&](int i) { return knock(imu, i, amp); })) filteredTrips++;

    MotionDetector b(baselineCfg());
    b.beginCalibration();
    if (run(b, 100, [&](int i) { return knock(imu, i, amp); })) baselineTrips++;
  }
  std::printf("    false trips over %d knocks: baseline=%d filtered=%d\n", trials, baselineTrips,
              filteredTrips);
  CHECK(filteredTrips == 0);
  CHECK(baselineTrips > filteredTrips);
}

static void test_pickup_detected_fast() {
  std::printf("pickup detected within 300 ms\n");
  for (int seed = 0; seed < 20; seed++) {
    SimImu imu(500 + seed);
    MotionDetector d;
    calibrate(d, imu);
    int detectedAt = -1;
    for (int i = 0; i < 100 && detectedAt < 0; i++) {
      if (d.update(pickup(imu, i))) detectedAt = i;
    }
    CHECK(detectedAt >= 0 && detectedAt <= 30);
  }
}

static void test_slow_tilt_detected() {
  std::printf("slow tilt (no sudden jerk) still detected\n");
  SimImu imu(7);
  MotionDetector d;
  calibrate(d, imu);
  bool hit = run(d, 300, [&](int i) {
    ImuSample s = imu.rest();
    const float angle = 0.0005f * i;  // reaches ~8.6 deg over 3 s
    s.ax += std::sin(angle);
    s.az += std::cos(angle) - 1.0f;
    return s;
  });
  CHECK(hit);
}

// ------------------------------------------------------------------ state machine tests
static std::vector<AlarmState> transitions;
static void record(AlarmState, AlarmState to, AlarmEvent, void*) { transitions.push_back(to); }

static void test_state_machine_happy_path() {
  std::printf("state machine: arm -> exit delay -> calibrate -> armed -> alarm -> disarm\n");
  transitions.clear();
  AlarmStateMachine sm(StateMachineConfig{10000, 30000});
  sm.setCallback(record);

  CHECK(sm.state() == AlarmState::Disarmed);
  CHECK(!sm.handle(AlarmEvent::Motion, 0));  // motion ignored while disarmed
  CHECK(sm.handle(AlarmEvent::Arm, 0));
  CHECK(sm.state() == AlarmState::Arming);
  CHECK(!sm.handle(AlarmEvent::Motion, 100));  // ignored during exit delay
  sm.tick(9999);
  CHECK(sm.state() == AlarmState::Arming);
  sm.tick(10000);
  CHECK(sm.state() == AlarmState::Calibrating);
  CHECK(sm.handle(AlarmEvent::CalibrationDone, 12000));
  CHECK(sm.state() == AlarmState::Armed);
  CHECK(sm.handle(AlarmEvent::Motion, 20000));
  CHECK(sm.state() == AlarmState::Alarm);
  CHECK(sm.alarmCount() == 1);
  CHECK(sm.handle(AlarmEvent::Disarm, 21000));
  CHECK(sm.state() == AlarmState::Disarmed);
  CHECK(transitions.size() == 5);
}

static void test_state_machine_toggle() {
  std::printf("state machine: toggle arms and disarms\n");
  AlarmStateMachine sm;
  sm.handle(AlarmEvent::Toggle, 0);
  CHECK(sm.state() == AlarmState::Arming);
  sm.handle(AlarmEvent::Toggle, 10);
  CHECK(sm.state() == AlarmState::Disarmed);
}

static void test_state_machine_alarm_timeout_rearms() {
  std::printf("state machine: alarm times out, re-calibrates, re-arms\n");
  AlarmStateMachine sm(StateMachineConfig{1000, 5000});
  sm.handle(AlarmEvent::Arm, 0);
  sm.tick(1000);
  sm.handle(AlarmEvent::CalibrationDone, 3000);
  sm.handle(AlarmEvent::Motion, 4000);
  sm.tick(8999);
  CHECK(sm.state() == AlarmState::Alarm);
  sm.tick(9000);
  CHECK(sm.state() == AlarmState::Calibrating);
  CHECK(sm.isRearming());
  sm.handle(AlarmEvent::CalibrationDone, 11000);
  CHECK(sm.state() == AlarmState::Armed);
  CHECK(!sm.isRearming());
}

static void test_state_machine_still_moving_after_alarm() {
  std::printf("state machine: still moving after alarm -> alarm again\n");
  AlarmStateMachine sm(StateMachineConfig{1000, 5000});
  sm.handle(AlarmEvent::Arm, 0);
  sm.tick(1000);
  // First arming: unstable calibration just retries
  sm.handle(AlarmEvent::CalibrationUnstable, 2000);
  CHECK(sm.state() == AlarmState::Calibrating);
  sm.handle(AlarmEvent::CalibrationDone, 4000);
  sm.handle(AlarmEvent::Motion, 5000);
  sm.tick(10000);
  CHECK(sm.state() == AlarmState::Calibrating);
  sm.handle(AlarmEvent::CalibrationUnstable, 12000);
  CHECK(sm.state() == AlarmState::Alarm);
  CHECK(sm.alarmCount() == 2);
}

static void test_state_machine_millis_rollover() {
  std::printf("state machine: survives millis() rollover\n");
  AlarmStateMachine sm(StateMachineConfig{10000, 30000});
  const uint32_t start = 0xFFFFF000u;  // ~4 s before rollover
  sm.handle(AlarmEvent::Arm, start);
  sm.tick(start + 5000);  // wrapped
  CHECK(sm.state() == AlarmState::Arming);
  sm.tick(start + 10000);
  CHECK(sm.state() == AlarmState::Calibrating);
}

int main() {
  test_calibration_learns_bias();
  test_calibration_rejects_movement();
  test_stationary_no_false_alarm();
  test_knocks_rejected_by_filter();
  test_pickup_detected_fast();
  test_slow_tilt_detected();
  test_state_machine_happy_path();
  test_state_machine_toggle();
  test_state_machine_alarm_timeout_rearms();
  test_state_machine_still_moving_after_alarm();
  test_state_machine_millis_rollover();

  std::printf("\n%d/%d checks passed\n", checks - failures, checks);
  return failures ? 1 : 0;
}
