// config.h - hardware pins and tunable parameters
#pragma once

// ---------------- Identity ----------------
#define DEVICE_ID "motion-alarm-01"
#define FIRMWARE_VERSION "1.0.0"

// ---------------- Pins (ESP32-C3 SuperMini / DevKitM-1) ----------------
// GPIO8/9 are strapping pins but are fine for I2C because the I2C pull-ups
// keep them high at boot.
#define PIN_I2C_SDA 8
#define PIN_I2C_SCL 9
#define PIN_BUZZER 4        // active buzzer (or passive, see BUZZER_PASSIVE)
#define PIN_ARM_BUTTON 3    // momentary button to GND, internal pull-up
#define PIN_STATUS_LED 5    // LED + 220 ohm resistor to GND

#define MPU6050_ADDR 0x68   // 0x69 if AD0 is tied high
#define I2C_CLOCK_HZ 400000

// ---------------- Buzzer ----------------
#define BUZZER_PASSIVE 0    // 1 = passive piezo driven with tone(), 0 = active buzzer
#define SIREN_FREQ_LOW 1800 // Hz, passive buzzer only
#define SIREN_FREQ_HIGH 2600

// ---------------- Timing ----------------
#define SAMPLE_RATE_HZ 100
#define EXIT_DELAY_MS 10000          // time to walk away after arming
#define ALARM_DURATION_MS 30000      // siren time per trigger
#define HEARTBEAT_INTERVAL_MS 60000  // status ping to the Raspberry Pi
#define BUTTON_DEBOUNCE_MS 50

// ---------------- Security ----------------
// If 0, the physical button can only ARM; disarming must come from the Pi
// (so a thief can't just press the button).
#define ALLOW_BUTTON_DISARM 1

// ---------------- Networking ----------------
#define HTTP_PORT 80                // local command server on the ESP32
#define NOTIFY_TIMEOUT_MS 3000
#define NOTIFY_RETRIES 3
#define NOTIFY_QUEUE_LEN 16
// Some ESP32-C3 SuperMini boards have a poor antenna match and fail to
// connect at full power. Set to 1 if WiFi won't connect.
#define WIFI_REDUCE_TX_POWER 0
