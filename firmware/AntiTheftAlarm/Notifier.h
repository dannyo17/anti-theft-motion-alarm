// Notifier.h - sends events to the Raspberry Pi over WiFi (HTTP POST, JSON).
//
// Runs in its own FreeRTOS task with a message queue, so a slow or offline
// network never blocks the 100 Hz sensor loop.
#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

struct AlertMessage {
  char event[20];    // "state_change", "heartbeat", "sensor_fault", "boot"
  char fromState[14];
  char toState[14];
  char cause[22];
  float accel;       // filtered accel metric (g)
  float gyro;        // filtered gyro metric (deg/s)
  float accelThr;
  float gyroThr;
  uint32_t alarmCount;
  uint32_t uptimeMs;
};

class Notifier {
 public:
  bool begin(const char* host, uint16_t port, const char* token, const char* deviceId);

  // Non-blocking. Returns false if the queue is full (message dropped).
  bool send(const AlertMessage& msg);

  uint32_t sentCount() const { return sent_; }
  uint32_t failedCount() const { return failed_; }

 private:
  static void taskEntry(void* self);
  void run();
  bool post(const AlertMessage& msg);

  QueueHandle_t queue_ = nullptr;
  char url_[96] = {0};
  const char* token_ = nullptr;
  const char* deviceId_ = nullptr;
  volatile uint32_t sent_ = 0;
  volatile uint32_t failed_ = 0;
};
