# Wiring (Raspberry Pi 5, as built)

The bench as wired on Dec 9 2026: one Raspberry Pi 5, three I2C breakouts on a breadboard, a feedback servo
on its own 5 V supply, and a logic analyzer on the Pi's pins. GPIO numbers are BCM numbers; pin numbers are
the 40-pin header's.

## Parts

| Part | Role |
|---|---|
| Raspberry Pi 5 | runs the control loop (QNX 8.0 card or Raspberry Pi OS card, same board) |
| PCA9685 16-channel PWM board (Teyleten) | servo PWM on channel 0; its OE pin is the hardware output cut |
| ADS1115 16-bit ADC (AITIAO) | reads the servo's position (pot wiper) on A0 |
| INA219 current sensor (HW-831B) | servo supply current, in series with the + line |
| Servo with a feedback wire | the joint; its 4th (white) wire is the pot wiper |
| 5 V 3 A AC/DC adapter (model 0530, centre positive) and a barrel-to-screw-terminal jack | servo power only |
| ELEGOO 400-point breadboard | I2C bus, OE pull-up, feedback divider, servo plug |
| 24 MHz 8-channel logic analyzer (USB 0925:3881, sigrok `fx2lafw`) | timing, fault marker, OE and servo PWM, measured outside the Pi |

## Pi header

Only pins 1-16 are used; 17-40 are empty. The 5 V pins (2 and 4) are never used: the servo has its own supply.

```
                                    Pi 5 header, pins 1-16
                                   odd (inner)    even (edge)
  3.3 V  -> breadboard + strip   [ 1] 3V3         5V  [ 2]   unused
  SDA    -> breadboard row 5     [ 3] GPIO2       5V  [ 4]   unused
  SCL    -> breadboard row 8     [ 5] GPIO3      GND  [ 6]   -> breadboard - strip
                                 [ 7] GPIO4   GPIO14  [ 8]
  GND    -> analyzer GND         [ 9] GND     GPIO15  [10]
  OE     -> breadboard row 11    [11] GPIO17  GPIO18  [12]
  fault marker -> analyzer CH2   [13] GPIO27     GND  [14]
  loop timing  -> analyzer CH1   [15] GPIO22  GPIO23  [16]
```

| Signal | GPIO | Pin | Goes to | Analyzer |
|---|---|---|---|---|
| 3.3 V | | 1 | breadboard + strip: logic VCC of all three breakouts, OE pull-up | |
| I2C SDA | 2 | 3 | breadboard row 5: ADS1115, PCA9685, INA219 SDA | |
| I2C SCL | 3 | 5 | breadboard row 8: ADS1115, PCA9685, INA219 SCL | |
| GND | | 6 | breadboard - strip: all grounds | |
| GND | | 9 | analyzer GND | GND |
| PCA9685 OE (active low) | 17 | 11 | breadboard row 11: PCA9685 OE, **10 kΩ pull-up to 3.3 V** | CH3 (D2) |
| Fault marker | 27 | 13 | analyzer only | CH2 (D1) |
| Loop timing | 22 | 15 | analyzer only: high while the loop works, low while it waits (period 2.000 ms) | CH1 (D0) |
| Servo PWM | | | PCA9685 channel 0 (breadboard row 26) | CH4 (D3) |

## Signal diagram

```
 Pi 5                                breakouts (logic VCC = 3.3 V from pin 1)
 pin 3 SDA ──row 5──┬── ADS1115  (0x48, ADDR to GND)
 pin 5 SCL ──row 8──┼── PCA9685  (0x40, plus 0x70 all-call)
                    └── INA219   (0x41, A0 pads bridged)

 pin 11 GPIO17 ──row 11──┬── PCA9685 OE   (low = outputs on)
                         ├── 10 kΩ ── 3.3 V  (Pi off, rebooting or not driving it: OE high = outputs off)
                         └── analyzer CH3

 pin 15 GPIO22 ── analyzer CH1   (loop timing)
 pin 13 GPIO27 ── analyzer CH2   (fault marker)
 pin 9  GND    ── analyzer GND
```

## Servo power and feedback

```
 5 V 3 A adapter ──barrel──> jack adapter
   (+) ──yellow──> INA219 VIN+ ══shunt══ VIN- ──blue──> PCA9685 V+  (green screw terminal, top)
   (-) ──grey──────────────────────────────────────────> PCA9685 GND (green screw terminal, bottom)

 PCA9685 channel 0 ─┬─ GND ──row 20── servo brown
                    ├─ V+  ──row 23── servo red
                    └─ PWM ──row 26── servo orange ──── analyzer CH4

 servo white (pot wiper) ──row 14── 10 kΩ ──row 17── 10 kΩ ── GND (- strip)
                                              │
                                              └──> ADS1115 A0   (A0 reads wiper / 2)
```

- The INA219 is in series with the supply's + line, so it measures all of the servo's current.
- The INA219's header VIN pins and the PCA9685's header V+ pin are empty; servo power uses the screw terminals.
- The PCA9685 board joins its terminal GND to its logic GND, so the servo supply, the breakouts and the Pi share one ground.
- The divider halves the wiper voltage, so the ADS1115 (on 3.3 V; inputs must stay below 3.6 V) is safe whatever
  the wiper does on a 5 V supply. The ADS1115 reads A0 on its ±4.096 V range; `jointcal` calibrates through the divider.

## Breadboard

Left-edge strips: + (red line) = 3.3 V from pin 1; - (blue line) = GND from pin 6. All wires are in columns a-d.
Rows 6-7, 9-10, 12-13 and 15-16 are left empty as gaps.

```
         |  a                b               c                  d
 row  5  |  Pi pin 3 (SDA)   ADS1115 SDA     PCA9685 SDA        INA219 SDA
 row  8  |  Pi pin 5 (SCL)   ADS1115 SCL     PCA9685 SCL        INA219 SCL
 row 11  |  Pi pin 11 (OE)   PCA9685 OE      10 kΩ to + strip   analyzer CH3
 row 14  |  servo white      .               10 kΩ to row 17    .
 row 17  |  .                ADS1115 A0      10 kΩ from row 14  10 kΩ to - strip
 row 20  |  PCA ch 0 GND     servo brown     .                  .
 row 23  |  PCA ch 0 V+      servo red       .                  .
 row 26  |  PCA ch 0 PWM     servo orange    analyzer CH4       .
```

| Strip | What is plugged in |
|---|---|
| + (3.3 V) | Pi pin 1, ADS1115 VDD, PCA9685 VCC, INA219 VCC, OE pull-up |
| - (GND) | Pi pin 6, ADS1115 GND, ADS1115 ADDR, PCA9685 GND, INA219 GND, the divider's lower 10 kΩ |

## The breakouts' pins

| Board | Pin | Connection |
|---|---|---|
| ADS1115 | VDD / GND | + strip / - strip |
| | SDA / SCL | row 5 / row 8 |
| | ADDR | - strip (address 0x48) |
| | A0 | row 17, the divider's midpoint |
| | ALRT, A1-A3 | empty |
| PCA9685 | GND / VCC | - strip / + strip (3.3 V logic) |
| | SDA / SCL | row 5 / row 8 |
| | OE | row 11 |
| | V+ (header pin) | empty; servo power comes in on the green screw terminal |
| | channel 0 (GND, V+, PWM) | rows 20, 23, 26 |
| INA219 | header order | VCC, GND, SCL, SDA, VIN-, VIN+ |
| | VCC / GND | + strip / - strip |
| | SDA / SCL | row 5 / row 8 |
| | VIN+ / VIN- | own screw terminal: supply + in, PCA9685 V+ out |

## Logic analyzer

| Case label | sigrok name | Signal | Connected to |
|---|---|---|---|
| CH1 | D0 | loop timing (GPIO 22) | Pi pin 15 |
| CH2 | D1 | fault marker (GPIO 27) | Pi pin 13 |
| CH3 | D2 | PCA9685 OE (GPIO 17) | breadboard row 11 |
| CH4 | D3 | servo PWM (PCA9685 channel 0) | breadboard row 26 |
| CH5-CH8 | D4-D7 | free | |
| GND | | ground | Pi pin 9 |

Pins 9, 11, 13 and 15 sit next to each other on the header's inner row, so GND, CH3, CH2 and CH1 go on four
neighbouring pins. The marker lead now and then picks up a 0.25-0.5 us spike from the timing lead beside it,
always on a timing edge; `tools/e2.py` ignores pulses under 2 us. The analyzer stays USB-powered from the
capturing computer while its leads are on the Pi.

Capture: `sigrok-cli -d fx2lafw --config samplerate=1m --samples N --channels D0,D1,D2,D3 -O csv -o out.csv`
(the E2 campaign script is `scripts/e2-capture.sh`).

## I2C addresses

| Chip | Default | Used here | How |
|---|---|---|---|
| PCA9685 | 0x40 | **0x40** | as shipped (it also answers on 0x70, its all-call address) |
| INA219 | 0x40 (clashes with the PCA9685) | **0x41** | A0 solder pads bridged (the pair under "I2C Address"); A1 open |
| ADS1115 | 0x48 | **0x48** | ADDR pin to GND |

The code's defaults match (`src/joint_hw.c`); another address is passed with `-P`, `-I` or `-A` to `jointd`
and `jointcal`. Bus scan on QNX with the servo wired: `sudo ~/ul/i2c_traffic -S` lists 0x40, 0x41, 0x48 and 0x70.

## Rules

- Every breakout's VCC goes to 3.3 V (pin 1), never 5 V: the breakouts pull SDA and SCL up to their own VCC,
  and the Pi 5's pins are 3.3 V only.
- The servo runs from its own 5 V supply, never the Pi's 5 V pins. Grounds are common.
- OE has a pull-up, so an unpowered or rebooting Pi means PCA9685 outputs off. The watchdog drives OE from its
  start; when the loop's heartbeats stop, it drives OE high and latches.
- Wiring changes only with the Pi shut down and the servo supply unplugged.

## Bring-up order (stack stopped)

1. `sudo ~/ul/i2c_traffic -S`: all three chips answer (list above).
2. `sudo ~/ul/jointcal`: drives the servo to 30 and 150 degrees and writes `~/ul/joint.cal`.
   It refuses to run while the watchdog is up, and it always turns the outputs off on exit.
3. Start the stack with the real `jointd` (`sudo sh slm-start.sh --real` on QNX; add `--reload` if our slm
   is already running), arm with `sudo ./loopctl arm`, and watch `~/ul/ulstat`.
