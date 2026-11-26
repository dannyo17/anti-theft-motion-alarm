# Wiring

## Parts
| Part | Notes |
|---|---|
| ESP32-C3 board | SuperMini or ESP32-C3-DevKitM-1 |
| MPU6050 breakout (GY-521) | 3.3 V I2C; the breakout has onboard pull-ups |
| Buzzer | 3.3 V active buzzer (or passive piezo, set `BUZZER_PASSIVE 1`). For a louder 5 V buzzer, drive it through an NPN transistor (e.g. 2N2222 + 1 kΩ base resistor + flyback diode) |
| Push button | momentary, normally open |
| LED + 220 Ω resistor | status indicator |
| Raspberry Pi | any model with WiFi or Ethernet on the same network |
| Power | USB-C power bank or 5 V supply |

## Connections

```
MPU6050        ESP32-C3
-------        --------
VCC   ───────  3V3
GND   ───────  GND
SDA   ───────  GPIO8
SCL   ───────  GPIO9
AD0   ───────  GND   (I2C address 0x68)

Buzzer +  ───  GPIO4        (active buzzer, <= ~20 mA; otherwise use a transistor)
Buzzer -  ───  GND

Button    ───  GPIO3 and GND   (internal pull-up, pressed = LOW)

GPIO5 ── 220Ω ── LED(+)  LED(-) ── GND
```

## Notes
- GPIO8 and GPIO9 are strapping pins on the C3. They work for I2C because the pull-ups hold them high at boot. Don't connect anything that pulls them low during reset.
- Mount the MPU6050 firmly to the protected object, for example with double-sided foam tape. A loose sensor rattles and produces exactly the noise the filter is designed to reject.
- All pin numbers are set in `firmware/AntiTheftAlarm/config.h`.
