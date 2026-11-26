// Mpu6050.h - minimal register-level MPU6050 driver (no external library)
#pragma once
#include <Arduino.h>
#include <Wire.h>

#include "MotionDetector.h"  // ImuSample

class Mpu6050 {
 public:
  explicit Mpu6050(uint8_t addr = 0x68) : addr_(addr) {}

  // Configures +/-2 g, +/-500 deg/s, 44 Hz digital low-pass, 100 Hz output rate.
  bool begin(TwoWire& wire = Wire);

  // Reads accel (g) and gyro (deg/s). Returns false on I2C error.
  bool read(ImuSample& out);

  uint8_t whoAmI() const { return whoAmI_; }

 private:
  bool writeReg(uint8_t reg, uint8_t value);
  bool readRegs(uint8_t reg, uint8_t* buf, uint8_t len);

  TwoWire* wire_ = nullptr;
  uint8_t addr_;
  uint8_t whoAmI_ = 0;
};
