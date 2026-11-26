// AlarmStateMachine.h
// Armed/disarmed state machine for the alarm. Hardware-independent.
//
//            Arm                exit delay           calibration ok
//  DISARMED -----> ARMING ---------------> CALIBRATING -------------> ARMED
//     ^                                     |    ^  ^                   |
//     |                       unstable      |    |  | alarm timeout      | motion
//     |                    (first arming)   +----+  |                    v
//     |                                             +--------------- ALARM
//     |  Disarm (from any state)                    unstable after an alarm
//     +----------------------------------------      (still being moved) -> ALARM
//
// After an alarm times out the device re-calibrates at its new resting
// position. If it is still being carried, calibration is unstable and the
// alarm re-triggers instead of silently re-arming.

#pragma once
#include <stdint.h>

enum class AlarmState : uint8_t { Disarmed, Arming, Calibrating, Armed, Alarm };

enum class AlarmEvent : uint8_t {
  Arm,
  Disarm,
  Toggle,               // single button: arm if disarmed, otherwise disarm
  CalibrationDone,
  CalibrationUnstable,
  Motion,
  Timeout               // internal: exit delay / alarm duration elapsed
};

struct StateMachineConfig {
  uint32_t exitDelayMs = 10000;      // time to walk away after arming
  uint32_t alarmDurationMs = 30000;  // how long the siren sounds per trigger
};

typedef void (*TransitionCallback)(AlarmState from, AlarmState to, AlarmEvent cause, void* ctx);

class AlarmStateMachine {
 public:
  explicit AlarmStateMachine(const StateMachineConfig& cfg = StateMachineConfig());

  void setCallback(TransitionCallback cb, void* ctx = nullptr) {
    cb_ = cb;
    ctx_ = ctx;
  }

  // Feed an external event. Returns true if it caused a transition.
  bool handle(AlarmEvent ev, uint32_t nowMs);

  // Call regularly to process timeouts.
  void tick(uint32_t nowMs);

  AlarmState state() const { return state_; }
  uint32_t timeInState(uint32_t nowMs) const { return nowMs - enteredAtMs_; }
  uint32_t alarmCount() const { return alarmCount_; }
  bool isRearming() const { return rearming_; }

  static const char* stateName(AlarmState s);
  static const char* eventName(AlarmEvent e);

 private:
  void transition(AlarmState to, AlarmEvent cause, uint32_t nowMs);

  StateMachineConfig cfg_;
  AlarmState state_ = AlarmState::Disarmed;
  uint32_t enteredAtMs_ = 0;
  uint32_t alarmCount_ = 0;
  bool rearming_ = false;  // calibrating after an alarm (vs. first arming)
  TransitionCallback cb_ = nullptr;
  void* ctx_ = nullptr;
};
