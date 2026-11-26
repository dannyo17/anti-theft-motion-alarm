// MotionDetector.cpp
#include "MotionDetector.h"

#include <math.h>

MotionDetector::MotionDetector(const DetectorConfig& cfg) : cfg_(cfg) {}

void MotionDetector::resetFilter() {
  accelEma_ = 0;
  gyroEma_ = 0;
  counter_ = 0;
  motion_ = false;
}

void MotionDetector::beginCalibration() {
  resetFilter();
  n_ = 0;
  for (int i = 0; i < 6; i++) {
    mean_[i] = 0;
    m2_[i] = 0;
  }

  if (!cfg_.useCalibration) {
    // Naive mode: assume the sensor is flat and perfect (z = +1 g, no gyro offset)
    const float flat[6] = {0, 0, 1, 0, 0, 0};
    for (int i = 0; i < 6; i++) bias_[i] = flat[i];
    accelSigma_ = gyroSigma_ = 0;
    accelThr_ = cfg_.minAccelThreshold;
    gyroThr_ = cfg_.minGyroThreshold;
    phase_ = Phase::Ready;
    return;
  }
  phase_ = Phase::Calibrating;
}

void MotionDetector::finishCalibration() {
  float var[6];
  for (int i = 0; i < 6; i++) var[i] = (n_ > 1) ? m2_[i] / (n_ - 1) : 0;

  // Noise of the deviation-vector magnitude ~ sqrt(sum of per-axis variances)
  accelSigma_ = sqrtf(var[0] + var[1] + var[2]);
  gyroSigma_ = sqrtf(var[3] + var[4] + var[5]);

  if (accelSigma_ > cfg_.maxCalibAccelSigma || gyroSigma_ > cfg_.maxCalibGyroSigma) {
    // Device was moving while we tried to learn "at rest" - reject.
    phase_ = Phase::Unstable;
    return;
  }

  for (int i = 0; i < 6; i++) bias_[i] = mean_[i];

  const float aThr = cfg_.sigmaMultiplier * accelSigma_;
  const float gThr = cfg_.sigmaMultiplier * gyroSigma_;
  accelThr_ = aThr > cfg_.minAccelThreshold ? aThr : cfg_.minAccelThreshold;
  gyroThr_ = gThr > cfg_.minGyroThreshold ? gThr : cfg_.minGyroThreshold;

  resetFilter();
  phase_ = Phase::Ready;
}

bool MotionDetector::update(const ImuSample& s) {
  const float v[6] = {s.ax, s.ay, s.az, s.gx, s.gy, s.gz};

  if (phase_ == Phase::Calibrating) {
    n_++;
    for (int i = 0; i < 6; i++) {
      const float delta = v[i] - mean_[i];
      mean_[i] += delta / n_;
      m2_[i] += delta * (v[i] - mean_[i]);
    }
    if (n_ >= cfg_.calibrationSamples) finishCalibration();
    return false;
  }

  if (phase_ != Phase::Ready) return false;

  // 1+2: bias-corrected deviation magnitudes
  float da2 = 0, dg2 = 0;
  for (int i = 0; i < 3; i++) {
    const float d = v[i] - bias_[i];
    da2 += d * d;
  }
  for (int i = 3; i < 6; i++) {
    const float d = v[i] - bias_[i];
    dg2 += d * d;
  }
  const float accelMag = sqrtf(da2);
  const float gyroMag = sqrtf(dg2);

  // 3: low-pass filter (alpha = 1 disables smoothing)
  const float a = cfg_.useFilter ? cfg_.emaAlpha : 1.0f;
  accelEma_ += a * (accelMag - accelEma_);
  gyroEma_ += a * (gyroMag - gyroEma_);

  // 4+5: threshold + persistence (leaky counter)
  const bool above = (accelEma_ > accelThr_) || (gyroEma_ > gyroThr_);
  if (above) {
    if (counter_ < cfg_.counterMax) counter_++;
  } else if (counter_ > 0) {
    counter_--;
  }

  const uint8_t needed = cfg_.useFilter ? cfg_.triggerCount : 1;
  motion_ = counter_ >= needed;
  return motion_;
}
