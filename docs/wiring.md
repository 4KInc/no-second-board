# Wiring (Raspberry Pi 5, 40-pin header, BCM GPIO numbers)

| Signal | GPIO | Header pin | Goes to | Analyzer |
|---|---|---|---|---|
| I2C SDA | 2 | 3 | PCA9685, ADS1115, INA219 SDA | CH4 |
| I2C SCL | 3 | 5 | PCA9685, ADS1115, INA219 SCL | CH5 |
| PCA9685 OE (active low) | 17 | 11 | PCA9685 OE, **10 kΩ pull-up to 3.3 V** | CH2 |
| Loop timing pin | 22 | 15 | analyzer only | CH0 |
| Fault marker | 27 | 13 | analyzer only | CH1 |
| Servo PWM | | | PCA9685 channel 0 | CH3 |
| 3.3 V | | 1 | breakout VCC (logic) | |
| GND | | 6, 9, 14 | all grounds, servo supply ground, analyzer GND | GND |

Rules:
- The servo runs from its own 5 V supply, never the Pi's 5 V pin. Grounds are common.
- The INA219 sits in series with the servo supply's + line.
- OE has a pull-up so an unpowered or rebooting Pi means PCA9685 outputs off.
- Timing pin: high while the loop is working, low while it waits. Period = 2.000 ms.
