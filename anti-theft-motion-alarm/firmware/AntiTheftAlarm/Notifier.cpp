// Notifier.cpp
#include "Notifier.h"

#include <HTTPClient.h>
#include <WiFi.h>

#include "config.h"

bool Notifier::begin(const char* host, uint16_t port, const char* token, const char* deviceId) {
  snprintf(url_, sizeof(url_), "http://%s:%u/api/events", host, port);
  token_ = token;
  deviceId_ = deviceId;

  queue_ = xQueueCreate(NOTIFY_QUEUE_LEN, sizeof(AlertMessage));
  if (!queue_) return false;

  // Same priority as the Arduino loop task (1): the C3 is single-core, so the
  // two tasks time-slice and the blocking HTTP call never stalls sampling.
  return xTaskCreate(taskEntry, "notifier", 6144, this, 1, nullptr) == pdPASS;
}

bool Notifier::send(const AlertMessage& msg) {
  if (!queue_) return false;
  return xQueueSend(queue_, &msg, 0) == pdTRUE;
}

void Notifier::taskEntry(void* self) { static_cast<Notifier*>(self)->run(); }

void Notifier::run() {
  AlertMessage msg;
  for (;;) {
    if (xQueueReceive(queue_, &msg, portMAX_DELAY) != pdTRUE) continue;

    bool ok = false;
    for (int attempt = 0; attempt < NOTIFY_RETRIES && !ok; attempt++) {
      if (WiFi.status() != WL_CONNECTED) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        continue;
      }
      ok = post(msg);
      if (!ok) vTaskDelay(pdMS_TO_TICKS(500 * (attempt + 1)));  // simple backoff
    }

    if (ok) sent_++;
    else {
      failed_++;
      Serial.printf("[NET] failed to deliver '%s' event\n", msg.event);
    }
  }
}

bool Notifier::post(const AlertMessage& m) {
  char body[512];
  snprintf(body, sizeof(body),
           "{\"device_id\":\"%s\",\"event\":\"%s\",\"from\":\"%s\",\"to\":\"%s\","
           "\"cause\":\"%s\",\"accel\":%.4f,\"gyro\":%.3f,\"accel_thr\":%.4f,"
           "\"gyro_thr\":%.3f,\"alarm_count\":%lu,\"uptime_ms\":%lu,\"rssi\":%d,"
           "\"ip\":\"%s\",\"fw\":\"%s\"}",
           deviceId_, m.event, m.fromState, m.toState, m.cause, m.accel, m.gyro,
           m.accelThr, m.gyroThr, (unsigned long)m.alarmCount, (unsigned long)m.uptimeMs,
           WiFi.RSSI(), WiFi.localIP().toString().c_str(), FIRMWARE_VERSION);

  HTTPClient http;
  http.setTimeout(NOTIFY_TIMEOUT_MS);
  http.setConnectTimeout(NOTIFY_TIMEOUT_MS);
  if (!http.begin(url_)) return false;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Api-Token", token_);

  const int code = http.POST((uint8_t*)body, strlen(body));
  http.end();
  return code >= 200 && code < 300;
}
