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
- Servo feedback wire (the pot wiper) goes to ADS1115 **AIN0**. ADS1115 ADDR to GND (address 0x48).

## I2C addresses

| Chip | Default | Used here | How |
|---|---|---|---|
| PCA9685 | 0x40 | **0x40** | as shipped |
| INA219 | 0x40 (clashes with the PCA9685) | **0x41** | bridge the INA219's A0 solder pad |
| ADS1115 | 0x48 | **0x48** | ADDR pin to GND |

Check before the first run: `sudo ~/ul/i2c_traffic -S` must list 0x40, 0x41, 0x48 (and 0x70, the PCA9685's
all-call address). If a board has to stay at another address, pass `-P`, `-I` or `-A` to `jointd` and `jointcal`.

## Power and voltage rules

- **Every breakout's VCC goes to 3.3 V (pin 1), never 5 V.** The breakouts pull SDA and SCL up to their own
  VCC, and the Pi 5's pins are 3.3 V only.
- The PCA9685's **V+ terminal** (servo power) takes the separate 5 V supply. Its VCC (logic) stays on 3.3 V.
- With the ADS1115 on 3.3 V, its inputs must stay below 3.6 V. A micro servo's pot wiper on a 5 V supply
  normally stays between about 0.5 and 2.5 V. **Measure it with a meter at both end stops before connecting.**
  If it goes above 3.3 V, use a 10 k/10 k divider and calibrate through it.

## First bring-up (stack stopped)

1. `sudo ~/ul/i2c_traffic -S`: all three chips answer.
2. `sudo ~/ul/jointcal`: drives the servo to 30 and 150 degrees, writes `~/ul/joint.cal`.
   It refuses to run while the watchdog is up, and it always turns the outputs off on exit.
3. Start the stack with the real `jointd` (no `-f`), arm, and watch `~/ul/ulstat`.
