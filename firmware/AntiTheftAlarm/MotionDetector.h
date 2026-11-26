// MotionDetector.h
// Hardware-independent movement detection for a 6-axis IMU (MPU6050).
//
// Pipeline per sample:
//   1. Bias correction  - subtract the at-rest mean of every axis (captured
//                         during calibration). For the accelerometer this also
//                         removes gravity, so tilting the device counts as motion.
//   2. Magnitude        - |accel deviation| (g) and |gyro deviation| (deg/s).
//   3. Low-pass filter  - exponential moving average (EMA) to smooth noise/spikes.
//   4. Adaptive threshold - max(fixed floor, k * measured noise sigma).
//   5. Persistence      - a leaky counter must stay above threshold for a
//                         number of samples before motion is confirmed, so a
//                         single knock or vibration burst does not trip it.
//
// "Baseline" mode (useCalibration=false, useFilter=false) reproduces a naive
// raw-threshold detector, which is useful for A/B false-alarm trials.
//
// No Arduino headers here on purpose: this file compiles on a PC for unit tests.

#pragma once
#include <stdint.h>

struct ImuSample {
  float ax, ay, az;  // acceleration in g
  float gx, gy, gz;  // angular rate in deg/s
};

struct DetectorConfig {
  bool useCalibration = true;         // bias correction + adaptive thresholds
  bool useFilter = true;              // EMA + persistence counter
  uint16_t calibrationSamples = 200;  // 2 s at 100 Hz
  float emaAlpha = 0.2f;              // 0..1, lower = smoother
  float sigmaMultiplier = 5.0f;       // threshold = k * noise sigma
  float minAccelThreshold = 0.03f;    // g      (floor for the adaptive threshold)
  float minGyroThreshold = 3.0f;      // deg/s
  float maxCalibAccelSigma = 0.03f;   // calibration rejected above this (device moving)
  float maxCalibGyroSigma = 2.0f;
  uint8_t triggerCount = 15;          // ~150 ms of sustained movement at 100 Hz
  uint8_t counterMax = 30;
};

class MotionDetector {
 public:
  enum class Phase : uint8_t { Idle, Calibrating, Ready, Unstable };

  explicit MotionDetector(const DetectorConfig& cfg = DetectorConfig());

  void setConfig(const DetectorConfig& cfg) { cfg_ = cfg; }
  const DetectorConfig& config() const { return cfg_; }

  // Start collecting at-rest samples. The device must be still.
  void beginCalibration();

  // Feed one sample. Returns true while movement is confirmed.
  bool update(const ImuSample& s);

  Phase phase() const { return phase_; }
  bool motion() const { return motion_; }

  float accelMetric() const { return accelEma_; }
  float gyroMetric() const { return gyroEma_; }
  float accelThreshold() const { return accelThr_; }
  float gyroThreshold() const { return gyroThr_; }
  float accelNoiseSigma() const { return accelSigma_; }
  float gyroNoiseSigma() const { return gyroSigma_; }
  uint8_t counter() const { return counter_; }
  const float* bias() const { return bias_; }

 private:
  void finishCalibration();
  void resetFilter();

  DetectorConfig cfg_;
  Phase phase_ = Phase::Idle;

  // Welford running mean/variance for the 6 axes during calibration
  uint16_t n_ = 0;
  float mean_[6] = {0};
  float m2_[6] = {0};

  float bias_[6] = {0, 0, 1, 0, 0, 0};
  float accelSigma_ = 0, gyroSigma_ = 0;
  float accelThr_ = 0, gyroThr_ = 0;

  float accelEma_ = 0, gyroEma_ = 0;
  uint8_t counter_ = 0;
  bool motion_ = false;
};
