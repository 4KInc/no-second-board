# Wiring (Raspberry Pi 5, as built)

The bench as wired on Dec 9 2026 (servo feedback rewired Dec 10; on Dec 11 the first servo, which had started hunting, was replaced with a spare, wired the same way, then `jointcal` and the advisor's calibration were run again): one Raspberry Pi 5, three I2C breakouts on a breadboard, a feedback servo
on its own 5 V supply, and a logic analyzer on the Pi's pins. GPIO numbers are BCM numbers; pin numbers are
the 40-pin header's.

<p align="center"><img src="media/bench.gif" alt="" width="560"><br><sub>The bench, from the demo video: the Pi 5, the breadboard and the servo.</sub></p>

## Parts

| Part | Role |
|---|---|
| Raspberry Pi 5 | runs the control loop (QNX 8.0 card or Raspberry Pi OS card, same board) |
| PCA9685 16-channel PWM board (Teyleten) | servo PWM on channel 0; its OE pin is the hardware output cut |
| ADS1115 16-bit ADC (AITIAO) | reads the servo's position (pot wiper) on A0 against A1 (the servo's ground) |
| INA219 current sensor (HW-831B) | servo supply current, in series with the + line |
| Servo with a feedback wire | the joint; its 4th (white) wire is the pot wiper |
| 5 V 3 A AC/DC adapter (model 0530, centre positive) and a barrel-to-screw-terminal jack | servo power only |
| ELEGOO 400-point breadboard | I2C bus, OE pull-up, feedback divider, servo plug |
| 24 MHz 8-channel logic analyzer (USB 0925:3881, sigrok `fx2lafw`) | timing, fault marker, OE and servo PWM, measured outside the Pi |

## Pi header

Only pins 1-16 are used; 17-40 are empty. The 5 V pins (2 and 4) are never used: the servo has its own supply.

| Use | Name | Pin | Pin | Name | Use |
|---:|---|:---:|:---:|---|---|
| 🟧 3.3 V → breadboard + strip | 3V3 | **1** | 2 | 5V | unused |
| 🟦 I2C SDA → row 5 | GPIO2 | **3** | 4 | 5V | unused |
| 🟦 I2C SCL → row 8 | GPIO3 | **5** | **6** | GND | ⬛ breadboard - strip |
| | GPIO4 | 7 | 8 | GPIO14 | |
| ⬛ analyzer GND | GND | **9** | 10 | GPIO15 | |
| 🟥 PCA9685 OE → row 11 | GPIO17 | **11** | 12 | GPIO18 | |
| 🟪 fault marker → analyzer CH2 | GPIO27 | **13** | 14 | GND | |
| 🟪 loop timing → analyzer CH1 | GPIO22 | **15** | 16 | GPIO23 | |

🟧 power · 🟦 I2C · 🟥 output cut (OE) · 🟪 analyzer only · 🟩 servo feedback · ⬛ ground. Odd pins are the header's inner row.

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

```mermaid
flowchart LR
  subgraph PI["Raspberry Pi 5"]
    P1["pin 1 · 3.3 V"]
    P3["pin 3 · GPIO2 SDA"]
    P5["pin 5 · GPIO3 SCL"]
    P6["pin 6 · GND"]
    P11["pin 11 · GPIO17 OE"]
    P15["pin 15 · GPIO22 loop timing"]
    P13["pin 13 · GPIO27 fault marker"]
    P9["pin 9 · GND"]
  end

  subgraph BUS["I2C bus · breadboard rows 5 (SDA) and 8 (SCL)"]
    ADS["ADS1115<br/>0x48 · ADDR to GND"]
    PCA["PCA9685<br/>0x40 · 0x70 all-call"]
    INA["INA219<br/>0x41 · A0 pads bridged"]
  end

  R11(("row 11"))
  PU["10 kΩ pull-up to 3.3 V<br/>Pi off or not driving:<br/>OE high = outputs off"]

  subgraph LA["Logic analyzer · fx2lafw"]
    CH1["CH1 · D0"]
    CH2["CH2 · D1"]
    CH3["CH3 · D2"]
    CH4["CH4 · D3"]
    LG["GND"]
  end

  P3 -->|SDA| BUS
  P5 -->|SCL| BUS
  P1 -.->|"+ strip · logic VCC"| BUS
  P6 -.->|"- strip"| BUS
  P11 --> R11
  PU --- R11
  R11 -->|"OE · low = outputs on"| PCA
  R11 --> CH3
  PCA -->|"channel 0 PWM · row 26"| CH4
  P15 --> CH1
  P13 --> CH2
  P9 --- LG

  classDef pi fill:#e8f5e9,stroke:#2e7d32,color:#1b5e20
  classDef i2c fill:#e3f2fd,stroke:#1565c0,color:#0d47a1
  classDef cut fill:#ffebee,stroke:#c62828,color:#b71c1c
  classDef la fill:#f3e5f5,stroke:#6a1b9a,color:#4a148c
  classDef gnd fill:#eceff1,stroke:#455a64,color:#263238
  class P1,P3,P5,P11,P13,P15 pi
  class P6,P9,LG gnd
  class ADS,PCA,INA i2c
  class R11,PU cut
  class CH1,CH2,CH3,CH4 la
```

## Servo power and feedback

```mermaid
flowchart LR
  AD["5 V 3 A adapter<br/>centre positive"] -->|barrel| JK["jack adapter"]
  JK -->|"+ · yellow"| VP1["INA219 VIN+"]
  VP1 ==>|"shunt · current measured"| VM["INA219 VIN-"]
  VM -->|blue| PV["PCA9685 V+<br/>green terminal, top"]
  JK -->|"- · grey"| PG["PCA9685 GND<br/>green terminal, bottom"]

  subgraph CH0["PCA9685 channel 0"]
    C0V["V+"]
    C0G["GND"]
    C0P["PWM"]
  end
  PV --> C0V
  PG --> C0G

  SV(["Servo"])
  C0V -->|"row 23 · red"| SV
  C0G -->|"row 20 · brown"| SV
  C0P -->|"row 26 · orange"| SV
  C0P --> LA4["analyzer CH4"]

  SV -->|"white · pot wiper · row 14"| R1["10 kΩ"]
  R1 --> MID(("row 17<br/>wiper / 2"))
  MID --> R2["10 kΩ"] --> SG["servo GND · row 20"]
  MID --> A0["ADS1115 A0 − A1<br/>±4.096 V range"]
  SG --> A1["ADS1115 A1"]

  classDef pwr fill:#fff3e0,stroke:#e65100,color:#bf360c
  classDef gnd fill:#eceff1,stroke:#455a64,color:#263238
  classDef sens fill:#e3f2fd,stroke:#1565c0,color:#0d47a1
  classDef servo fill:#e8f5e9,stroke:#2e7d32,color:#1b5e20
  classDef la fill:#f3e5f5,stroke:#6a1b9a,color:#4a148c
  class AD,JK,PV,C0V pwr
  class PG,C0G,GND gnd
  class VP1,VM,A0,A1,R1,R2,MID,SG sens
  class SV,C0P servo
  class LA4 la
```

- The INA219 is in series with the supply's + line, so it measures all of the servo's current.
- The INA219's header VIN pins and the PCA9685's header V+ pin are empty; servo power uses the screw terminals.
- The PCA9685 board joins its terminal GND to its logic GND, so the servo supply, the breakouts and the Pi share one ground.
- The divider halves the wiper voltage, so the ADS1115 (on 3.3 V; inputs must stay below 3.6 V) is safe whatever
  the wiper does on a 5 V supply. The ADS1115 reads A0 − A1 on its ±4.096 V range; `jointcal` calibrates through the divider.
- The divider's lower end and A1 sit on row 20, the servo's own ground, not on the − strip (since Dec 10). The servo's
  return current lifts row 20 above the − strip while it pushes; measured against the − strip, the angle read about
  9.0° high at 400 mA and more (median of the clean phase, results/detect-qnx-real-20261210-222554); against
  row 20, 4.9° (results/detect-qnx-real-20261210-230409). The rest is in the servo's own cable, where the motor
  and the pot share the brown wire. `jointd -a 0` still reads A0 against GND.

## Breadboard

Left-edge strips: + (red line) = 3.3 V from pin 1; - (blue line) = GND from pin 6. All wires are in columns a-d, except ADS1115 A1 (row 20, e).
Rows 6-7, 9-10, 12-13 and 15-16 are left empty as gaps.

| Row | Signal | a | b | c | d |
|---:|---|---|---|---|---|
| 5 | 🟦 SDA | Pi pin 3 | ADS1115 SDA | PCA9685 SDA | INA219 SDA |
| 8 | 🟦 SCL | Pi pin 5 | ADS1115 SCL | PCA9685 SCL | INA219 SCL |
| 11 | 🟥 OE | Pi pin 11 | PCA9685 OE | 10 kΩ to + strip | analyzer CH3 |
| 14 | 🟩 feedback | servo white | | 10 kΩ to row 17 | |
| 17 | 🟩 feedback / 2 | | ADS1115 A0 | 10 kΩ from row 14 | 10 kΩ to row 20 |
| 20 | ⬛ servo GND | PCA9685 ch 0 GND | servo brown | | 10 kΩ from row 17 (and ADS1115 A1 in e) |
| 23 | 🟧 servo V+ | PCA9685 ch 0 V+ | servo red | | |
| 26 | 🟪 servo PWM | PCA9685 ch 0 PWM | servo orange | analyzer CH4 | |

| Strip | What is plugged in |
|---|---|
| + (3.3 V) | Pi pin 1, ADS1115 VDD, PCA9685 VCC, INA219 VCC, OE pull-up |
| - (GND) | Pi pin 6, ADS1115 GND, ADS1115 ADDR, PCA9685 GND, INA219 GND |

## The breakouts' pins

| Board | Pin | Connection |
|---|---|---|
| ADS1115 | VDD / GND | + strip / - strip |
| | SDA / SCL | row 5 / row 8 |
| | ADDR | - strip (address 0x48) |
| | A0 | row 17, the divider's midpoint |
| | A1 | row 20, the servo's ground (A0 is read against it) |
| | ALRT, A2-A3 | empty |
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
