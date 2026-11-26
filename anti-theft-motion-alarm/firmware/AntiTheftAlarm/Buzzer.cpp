// Buzzer.cpp
#include "Buzzer.h"

void Buzzer::begin() {
  pinMode(pin_, OUTPUT);
  output(false, 0);
}

void Buzzer::output(bool on, uint16_t freq) {
  on_ = on;
  if (passive_) {
    if (on) tone(pin_, freq);
    else noTone(pin_);
  } else {
    digitalWrite(pin_, on ? HIGH : LOW);
  }
}

void Buzzer::chirp(uint8_t count, uint16_t onMs, uint16_t offMs) {
  if (count == 0) return;
  mode_ = Mode::Chirp;
  chirpsLeft_ = count;
  onMs_ = onMs;
  offMs_ = offMs;
  output(true, freqHigh_);
  nextToggleMs_ = millis() + onMs_;
}

void Buzzer::siren() {
  mode_ = Mode::Siren;
  high_ = true;
  output(true, freqHigh_);
  nextToggleMs_ = millis() + 250;
}

void Buzzer::stop() {
  mode_ = Mode::Off;
  chirpsLeft_ = 0;
  output(false, 0);
}

void Buzzer::update(uint32_t nowMs) {
  if (mode_ == Mode::Off || (int32_t)(nowMs - nextToggleMs_) < 0) return;

  if (mode_ == Mode::Chirp) {
    if (on_) {
      output(false, 0);
      if (--chirpsLeft_ == 0) {
        mode_ = Mode::Off;
        return;
      }
      nextToggleMs_ = nowMs + offMs_;
    } else {
      output(true, freqHigh_);
      nextToggleMs_ = nowMs + onMs_;
    }
  } else {  // Siren
    if (passive_) {
      // Two-tone wail: alternate frequency every 250 ms
      high_ = !high_;
      output(true, high_ ? freqHigh_ : freqLow_);
      nextToggleMs_ = nowMs + 250;
    } else {
      // Active buzzer: pulse 200 ms on / 100 ms off
      output(!on_, 0);
      nextToggleMs_ = nowMs + (on_ ? 200 : 100);
    }
  }
}
