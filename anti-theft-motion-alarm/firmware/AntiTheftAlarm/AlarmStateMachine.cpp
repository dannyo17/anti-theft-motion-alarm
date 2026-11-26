// AlarmStateMachine.cpp
#include "AlarmStateMachine.h"

AlarmStateMachine::AlarmStateMachine(const StateMachineConfig& cfg) : cfg_(cfg) {}

void AlarmStateMachine::transition(AlarmState to, AlarmEvent cause, uint32_t nowMs) {
  const AlarmState from = state_;
  state_ = to;
  enteredAtMs_ = nowMs;

  if (to == AlarmState::Alarm) alarmCount_++;
  if (to == AlarmState::Disarmed || to == AlarmState::Armed) rearming_ = false;

  if (cb_) cb_(from, to, cause, ctx_);
}

bool AlarmStateMachine::handle(AlarmEvent ev, uint32_t nowMs) {
  if (ev == AlarmEvent::Toggle) {
    ev = (state_ == AlarmState::Disarmed) ? AlarmEvent::Arm : AlarmEvent::Disarm;
  }

  switch (ev) {
    case AlarmEvent::Disarm:
      if (state_ != AlarmState::Disarmed) {
        transition(AlarmState::Disarmed, ev, nowMs);
        return true;
      }
      return false;

    case AlarmEvent::Arm:
      if (state_ == AlarmState::Disarmed) {
        transition(AlarmState::Arming, ev, nowMs);
        return true;
      }
      return false;

    case AlarmEvent::CalibrationDone:
      if (state_ == AlarmState::Calibrating) {
        transition(AlarmState::Armed, ev, nowMs);
        return true;
      }
      return false;

    case AlarmEvent::CalibrationUnstable:
      if (state_ == AlarmState::Calibrating) {
        // After an alarm: still moving -> it is being carried off.
        // First arming: just retry calibration (self-transition restarts it).
        transition(rearming_ ? AlarmState::Alarm : AlarmState::Calibrating, ev, nowMs);
        return true;
      }
      return false;

    case AlarmEvent::Motion:
      if (state_ == AlarmState::Armed) {
        transition(AlarmState::Alarm, ev, nowMs);
        return true;
      }
      return false;

    default:
      return false;
  }
}

void AlarmStateMachine::tick(uint32_t nowMs) {
  const uint32_t elapsed = nowMs - enteredAtMs_;  // unsigned math is millis()-rollover safe

  if (state_ == AlarmState::Arming && elapsed >= cfg_.exitDelayMs) {
    rearming_ = false;
    transition(AlarmState::Calibrating, AlarmEvent::Timeout, nowMs);
  } else if (state_ == AlarmState::Alarm && elapsed >= cfg_.alarmDurationMs) {
    rearming_ = true;
    transition(AlarmState::Calibrating, AlarmEvent::Timeout, nowMs);
  }
}

const char* AlarmStateMachine::stateName(AlarmState s) {
  switch (s) {
    case AlarmState::Disarmed: return "DISARMED";
    case AlarmState::Arming: return "ARMING";
    case AlarmState::Calibrating: return "CALIBRATING";
    case AlarmState::Armed: return "ARMED";
    case AlarmState::Alarm: return "ALARM";
  }
  return "UNKNOWN";
}

const char* AlarmStateMachine::eventName(AlarmEvent e) {
  switch (e) {
    case AlarmEvent::Arm: return "arm";
    case AlarmEvent::Disarm: return "disarm";
    case AlarmEvent::Toggle: return "toggle";
    case AlarmEvent::CalibrationDone: return "calibration_done";
    case AlarmEvent::CalibrationUnstable: return "calibration_unstable";
    case AlarmEvent::Motion: return "motion";
    case AlarmEvent::Timeout: return "timeout";
  }
  return "unknown";
}
