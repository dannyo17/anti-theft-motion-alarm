// Buzzer.h - non-blocking buzzer patterns (chirps and siren)
#pragma once
#include <Arduino.h>

class Buzzer {
 public:
  Buzzer(uint8_t pin, bool passive, uint16_t freqLow = 1800, uint16_t freqHigh = 2600)
      : pin_(pin), passive_(passive), freqLow_(freqLow), freqHigh_(freqHigh) {}

  void begin();
  void chirp(uint8_t count, uint16_t onMs = 60, uint16_t offMs = 90);
  void siren();  // continuous until stop()
  void stop();
  void update(uint32_t nowMs);  // call every loop
  bool isSiren() const { return mode_ == Mode::Siren; }

 private:
  enum class Mode : uint8_t { Off, Chirp, Siren };
  void output(bool on, uint16_t freq);

  uint8_t pin_;
  bool passive_;
  uint16_t freqLow_, freqHigh_;

  Mode mode_ = Mode::Off;
  bool on_ = false;
  uint8_t chirpsLeft_ = 0;
  uint16_t onMs_ = 60, offMs_ = 90;
  uint32_t nextToggleMs_ = 0;
  bool high_ = false;  // siren tone toggle
};
