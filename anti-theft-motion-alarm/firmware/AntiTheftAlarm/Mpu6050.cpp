// Mpu6050.cpp
#include "Mpu6050.h"

namespace {
constexpr uint8_t REG_SMPLRT_DIV = 0x19;
constexpr uint8_t REG_CONFIG = 0x1A;
constexpr uint8_t REG_GYRO_CONFIG = 0x1B;
constexpr uint8_t REG_ACCEL_CONFIG = 0x1C;
constexpr uint8_t REG_ACCEL_XOUT_H = 0x3B;
constexpr uint8_t REG_PWR_MGMT_1 = 0x6B;
constexpr uint8_t REG_WHO_AM_I = 0x75;

constexpr float ACCEL_LSB_PER_G = 16384.0f;  // +/-2 g
constexpr float GYRO_LSB_PER_DPS = 65.5f;    // +/-500 deg/s
}  // namespace

bool Mpu6050::writeReg(uint8_t reg, uint8_t value) {
  wire_->beginTransmission(addr_);
  wire_->write(reg);
  wire_->write(value);
  return wire_->endTransmission() == 0;
}

bool Mpu6050::readRegs(uint8_t reg, uint8_t* buf, uint8_t len) {
  wire_->beginTransmission(addr_);
  wire_->write(reg);
  if (wire_->endTransmission(false) != 0) return false;
  if (wire_->requestFrom(addr_, len) != len) return false;
  for (uint8_t i = 0; i < len; i++) buf[i] = wire_->read();
  return true;
}

bool Mpu6050::begin(TwoWire& wire) {
  wire_ = &wire;

  if (!readRegs(REG_WHO_AM_I, &whoAmI_, 1)) return false;
  // Genuine parts return 0x68; many clones return 0x70, 0x72 or 0x98 but work the same.

  if (!writeReg(REG_PWR_MGMT_1, 0x80)) return false;  // device reset
  delay(100);
  if (!writeReg(REG_PWR_MGMT_1, 0x01)) return false;  // wake, clock = gyro X PLL
  delay(10);
  if (!writeReg(REG_CONFIG, 0x03)) return false;        // DLPF ~44 Hz
  if (!writeReg(REG_SMPLRT_DIV, 9)) return false;       // 1 kHz / (1 + 9) = 100 Hz
  if (!writeReg(REG_GYRO_CONFIG, 0x08)) return false;   // +/-500 deg/s
  if (!writeReg(REG_ACCEL_CONFIG, 0x00)) return false;  // +/-2 g
  return true;
}

bool Mpu6050::read(ImuSample& out) {
  uint8_t b[14];
  if (!readRegs(REG_ACCEL_XOUT_H, b, sizeof(b))) return false;

  auto s16 = [&](int i) { return (int16_t)((b[i] << 8) | b[i + 1]); };

  out.ax = s16(0) / ACCEL_LSB_PER_G;
  out.ay = s16(2) / ACCEL_LSB_PER_G;
  out.az = s16(4) / ACCEL_LSB_PER_G;
  // bytes 6-7 = temperature (unused)
  out.gx = s16(8) / GYRO_LSB_PER_DPS;
  out.gy = s16(10) / GYRO_LSB_PER_DPS;
  out.gz = s16(12) / GYRO_LSB_PER_DPS;
  return true;
}
