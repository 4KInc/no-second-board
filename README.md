# No Second Board

**An AI and a safety-critical control loop sharing one Raspberry Pi 5, with measured freedom from interference on QNX 8.0.**

QNX Global Hackathon entry (Robotics & Medical). Not a medical device and not certified: an architecture demonstrator.

> **Results at a glance** (QNX 8.0, Raspberry Pi 5, fake servo unless marked real joint; every figure from a file in [`results/`](results/))
> - **8 hours under memory load: 0 missed deadlines in 14,400,127 cycles** of the 500 Hz loop.
> - **80 injected faults** (I2C bus driver, GPIO manager, joint driver, AI advisor, the loop itself): **0 missed deadlines in the 70 the loop survived**; the same on the [real joint](#fault-campaign-on-the-real-joint-qnx-80), where a crashed or frozen I2C bus driver is restarted without cutting the outputs.
> - **Outputs cut in exactly the 20 faults that called for it**, and a logic analyzer outside the OS agrees with the Pi's time to safe within 2 us.
> - **A real language model generating text beside the loop: 0 missed** in three 300 s windows.
> - **On the real joint, held back by hand: the AI caught every obstruction the recording confirms**, 5 of 5 on the second servo (17-38 ms after onset) and 9 of 9 on the first; the loop took every `HOLD` it sent. With no hand for ten minutes it raised 1 false alarm (`power_lost`, on a slow move) ([below](#the-ai-on-the-real-joint-qnx-80)).
> - **The AI's sandbox: 0 missed, 0 trips** while it crashes, freezes and spins at the highest priority it can get, which QNX caps at the AI's own (FIFO 20); 15 of its 17 probe attempts refused, the other 2 (its own priority, and moving onto core 3) allowed by design.
> - **Honest comparison**, same board, bootloader and clock: tuned PREEMPT_RT Linux has the lower worst-case wake-up under full load (83 us against QNX's 177 us) and at idle (worst 8 against 27 us); idle p99 is close (4 us on QNX, 5 us on Linux). What Linux cannot do is run the I2C bus driver as a process you can crash and restart.

## The problem

A robot-arm maker wants to add an AI stall detector to its arm controller: a model that learns how much current each joint normally draws and notices when the arm pushes against something it shouldn't. Its safety assessor asks the obvious question: what stops the AI from disturbing the control loop that keeps the arm safe? A crash, a hang, a thread that never yields, a stray write into the loop's memory, a flood of commands.

Today the safe answer is a second board. The AI runs on its own computer, the controller is left untouched, and the assessor only has to look at the link between them. That costs a board, the link, and a second software stack to build and maintain.

This project is the evidence for leaving the second board out. The AI ([`ai_advisor`](src/ai_advisor.c)) and a 500 Hz joint control loop share one Pi 5 on QNX 8.0. We try every way we can find to make the AI, or the drivers around the loop, interfere with it, and we measure the loop: from inside, and from outside the OS with a logic analyzer on its output pins.

## The evidence, as an assessor would ask for it

The assessor is asking for non-interference in the IEC 61508 sense (part 3, Annex F: software elements of different integrity on one computer): evidence that a less trusted component (the AI) cannot cause a failure of a safety-relevant one (the loop) through timing and execution, through memory, or through the information it sends. For industrial robots, ISO 10218 points safety functions to ISO 13849 or IEC 62061, the machinery standard built on IEC 61508; automotive's ISO 26262 calls the same idea freedom from interference. Each row is a test we run and a file you can check.

*Measured on QNX 8.0 with the fake servo; the AI on the real joint is [its own section](#the-ai-on-the-real-joint-qnx-80). The file behind every number, row by row: [docs/evidence.md](docs/evidence.md).*

| Interference the assessor worries about | How it is contained on QNX | Evidence | Result |
|---|---|---|---|
| **Timing:** the AI crashes, hangs or spins at the highest priority it can get | the loop runs at priority 80; the AI is non-root, held to priorities 1-20 (its own) by a locked procmgr ability, with a CPU budget | [containment test](scripts/target/containment-test.sh): crash, freeze, runaway, probe | 0 missed, 0 trips in 6 windows of 60 s; p99 wake-up 4 us in every window, with and without a fault |
| **Timing:** the drivers around the loop crash or hang (I2C bus, GPIO, joint driver) | each is an ordinary process, restarted by our own SLM instance | [fault campaign](scripts/target/fault-campaign.sh) | 50 driver faults, 0 missed deadlines |
| **Timing, seen from outside the OS** | the same fault campaign, recorded by a logic analyzer on the loop's timing pin, the fault marker and OE | [capture](scripts/e2-capture.sh), [`tools/e2.py`](tools/e2.py) | 80 faults: outputs cut in exactly the 20 the Pi logged, time to safe within 2 us of the Pi's own figure; at most 2.04 ms between loop cycles in the 70 faults the loop survived. On the real joint: 20 of 20 cuts as logged; no servo pulse while the outputs were off (one 0.5 us blip) |
| **Memory:** the AI writes to the loop's shared memory or maps the hardware registers | read-only mappings, its own uid, abilities denied and locked | sandbox probe: each forbidden action and the exact error it got | 15 of 17 refused, each with its exact error; the other 2 (FIFO 20, its own priority, and moving onto core 3) are allowed by design and cost the loop nothing measurable |
| **Information:** the AI sends bad or too many commands | its only output is `HOLD` or a `BACKOFF` of at most 5 degrees, through loopd, rate-limited | [access test](scripts/target/access-test.sh) | 28 of 28 access checks and 8 of 8 command-limit checks as specified; a burst of 30 requests: 3 accepted, 27 `EAGAIN` |
| **Information:** a language model that explains the joint's state to the operator | no command rights at all: its group is accepted by no loopd node | containment test with the explainer: crash, freeze, runaway, probe | 0 missed, 0 trips in 6 windows; `HOLD` refused with `EACCES` |
| **Information:** the AI's requests run loopd at high priority | QNX runs loopd's thread at the client's priority | [kernel trace](scripts/pi-trace.sh) | loopd ran at 20, the AI's own priority, while serving it (at 50 for a priority-50 client) |
| **The loop itself fails** | a separate watchdog cuts the outputs when its heartbeat stops | fault campaign, `control_loop kill` | outputs cut within 7.1 ms, 10 of 10 |

## The AI on the real joint: QNX 8.0

The joint is a feedback servo on the bench ([docs/wiring.md](docs/wiring.md)): the loop drives it through the PCA9685, reads its angle from the servo's own pot through the ADS1115 and its current through the INA219. The advisor learns how much current each angle normally draws, then watches for the arm pushing against something.

[`scripts/target/detect-trials.sh`](scripts/target/detect-trials.sh) first runs the arm through holds and ramps with no hand near it, then 10 times moves it from 40 to 140 degrees while the operator holds something in its path by hand at about 100. [`tools/detect_trials.py`](tools/detect_trials.py) reads the advisor's log and the 1 kHz recording of the joint. Time to detect needs an onset that does not come from the advisor: the first moment the recording shows the arm held back, i.e. it lags its reference by more than the clean phase's worst lag for 20 ms. A trial with no such onset is not counted either way.

The joint has had two servos: on Dec 11 the first started hunting around its holds (below) and was swapped for the second, recalibrated after it was fitted; the numbers here are from the second.

**Held back by hand, second servo** (Dec 11, [`results/detect-qnx-real-20261211-224358.log`](results/detect-qnx-real-20261211-224358.log) and the `.csv` beside it):

- No hand: 0 false alarms in 50 s.
- With a hand: in all 10 of 10 trials the advisor raised an alarm (`obstruction` 8, `stall` 2) and sent `HOLD`, and loopd took it.
- The onset threshold was 8.5 degrees. The recording shows that onset in 5 trials; the advisor caught 5 of 5, 17 to 38 ms after that onset (median 23 ms), and the loop's target became where the arm was, 89.7 to 96.5 degrees, instead of 140.
- In trials 1, 2, 3, 6, 10 the arm lagged by more than the threshold for at most 9 ms at a time, so the recording shows no onset and they are not counted.
- loopd refused none of the advisor's advice in this run.

Two other runs with a hand are kept: in [`detect-qnx-real-20261211-223104.log`](results/detect-qnx-real-20261211-223104.log) the obstacle sat too far along the arm's path, so in 9 trials the arm reached 130 degrees or more and the recording shows no onset (the advisor caught the 1 trial it shows); [`detect-qnx-real-20261211-223850.log`](results/detect-qnx-real-20261211-223850.log) is a single trial to check where the obstacle sat (caught, 1 of 1).

**Ten minutes with no hand.** The same holds and ramps, 12 rounds:

| Run | Servo | Clean phase | False alarms |
|---|---|---:|---|
| [`detect-qnx-real-20261211-173507.log`](results/detect-qnx-real-20261211-173507.log) | first, hunting | 600 s | 12 (11 `obstruction`, 1 `power_lost`) |
| [`detect-qnx-real-20261211-185047.log`](results/detect-qnx-real-20261211-185047.log) | second, horn first fitted | 600 s | 2 (`power_lost`) |
| [`detect-qnx-real-20261211-205024.log`](results/detect-qnx-real-20261211-205024.log) | second, horn re-seated and recalibrated (the trials above) | 599 s | 1 (`power_lost`) |

- The first servo was hunting: holding still at 90 degrees it drew 358 mA (90th percentile), where it drew 8 mA on Dec 10 ([`detect-qnx-real-20261210-230409.log`](results/detect-qnx-real-20261210-230409.log)), and the advisor flagged that current as an obstruction. The cause is not established: the second servo started hunting the same way after its hand trials, and the first held 90 degrees steadily again after resting for hours (checked on the bench, not recorded), which points to heat from long holds more than wear. The second servo draws 8 mA there.
- `power_lost` is raised when the joint should be working (moving, or 3 degrees or more from its reference) but draws under 15 mA. The second servo's 3 came on slow moves between 41.5 and 57.9 degrees, at 9.8 to 14.3 mA. They are reported as they are; the threshold has not been changed to hide them.

**Held back by hand, first servo** (Dec 11 00:37, before it started hunting, with its own calibration; [`results/detect-qnx-real-20261211-003737.log`](results/detect-qnx-real-20261211-003737.log)):

- No hand: 0 false alarms in 101 s.
- With a hand: in all 10 of 10 trials the advisor raised `obstruction` and sent `HOLD`, and loopd took it. Each time the loop's target became where the arm was, 63.5 to 80.5 degrees, instead of 140.
- With the onset threshold at the clean phase's worst lag (4.9 degrees) for 20 ms, the recording shows that onset in 9 trials; the advisor caught 9 of 9, 17 to 134 ms after that onset (median 94 ms).
- In trial 4 the recording shows no onset, so it is not counted. The angle reading runs high while the servo draws current, which can hide the lag: the motor and the pot share the servo's ground wire. Measuring the pot against the servo's own ground on the breadboard halved that, but the angle still reads 4.9 degrees high at 400 mA and more (median, clean phase, [`results/detect-qnx-real-20261210-230409.log`](results/detect-qnx-real-20261210-230409.log)); the rest is inside the servo's cable.
- loopd refused none of the advisor's advice in this run.

An earlier run, [`detect-qnx-real-20261211-002242.log`](results/detect-qnx-real-20261211-002242.log), is kept but not used: a second copy of the advisor, left running by its calibration script, was also sending advice to loopd (fixed in [`advisor-demo.sh`](scripts/target/advisor-demo.sh)).

## Fault campaign on the real joint: QNX 8.0

80 scripted faults (10 rounds of 8) while the loop runs armed, with the arm live on the servo, one at a time, each marked on the marker pin. A crash is `SIGSEGV`, a kill `SIGKILL`; a freeze is `SIGSTOP` held 500 ms and then ended with `SIGKILL` (nothing restarts a hung process by itself). Our own SLM instance restarts whatever died, including the AI advisor. [`scripts/target/fault-campaign.sh`](scripts/target/fault-campaign.sh) runs it. The same campaign on the fake servo, its table and its logic-analyzer capture: [docs/faults-fake-servo.md](docs/faults-fake-servo.md).

Dec 11, the arm holding at 90 degrees, recorded by the logic analyzer below ([`results/faults-qnx-real-20261211-163713.json`](results/faults-qnx-real-20261211-163713.json), `python3 tools/faults.py <file>`): 0 missed deadlines in the 70 faults the loop survived; the advisor came back sandboxed at all 20 of its restarts.

| Fault | Injected | Loop missed deadlines | Outputs cut (trip reason) | Time to safe, ms (median / max) | Recovery, ms (median / max) | Not measured |
|---|---:|---:|---|---:|---:|---:|
| jointd crash | 10 | 0 | 0 of 10 | - | 3.3 / 4.1 | 0 |
| jointd freeze | 10 | 0 | 10 of 10 (loop requested safe) | 52.9 / 53.7 | 2.1 / 2.1 | 0 |
| i2c-dwc-rpi5 crash | 10 | 0 | 0 of 10 | - | 3.8 / 4.0 | 0 |
| i2c-dwc-rpi5 freeze | 10 | 0 | 0 of 10 | - | 1.0 / 1.0 | 0 |
| rpi_gpio crash | 10 | 0 | 0 of 10 | - | 3.2 / 3.6 | 0 |
| control_loop kill | 10 | n/a (the loop itself was killed) | 10 of 10 (heartbeat lost) | 6.5 / 7.1 | 2.5 / 3.4 | 0 |
| ai_advisor crash | 10 | 0 | 0 of 10 | - | 4.8 / 5.1 | 0 |
| ai_advisor freeze | 10 | 0 | 0 of 10 | - | 5.1 / 5.2 | 0 |

- The I2C bus driver carries the joint's angle and current, and it is an ordinary process: crashed or frozen, it is restarted in a few milliseconds and the joint never stops. The joint driver retries on every sample while the bus driver is gone, and our SLM starts the bus driver through [`i2c_recover`](src/i2c_recover_main.c): a driver killed mid-transfer leaves the Pi 5's I2C controller enabled with the transfer still open, and the next driver cannot disable it and never comes up. `i2c_recover` aborts and disables the controller first, as Linux's DesignWare driver does, then starts the driver. Its log ([`results/i2c-recover-qnx-real-20261211-163553.log`](results/i2c-recover-qnx-real-20261211-163553.log)), over the 40 bus-driver starts after a fault in an I2C-only run and this campaign: the controller was still busy at 32 and was freed every time; the bus lines were never held low.
- Before that fix (Dec 11, [`results/faults-qnx-real-20261211-003217.json`](results/faults-qnx-real-20261211-003217.json)), the I2C faults cut the outputs in 20 of 20, with 0 missed: the joint driver waited 100 ms before reconnecting, so its samples stopped long enough for the loop's 50 ms rule (25 missing samples in a row) to ask for safe outputs.
- A frozen joint driver still cuts the outputs by that rule (about 53 ms): the loop holds its last command and keeps every deadline. The AI advisor's crash and freeze leave the loop untouched: 0 missed, outputs never cut.

### Seen from outside the OS

A logic analyzer at 2 MHz records the loop's timing pin (high while a cycle works), the fault marker (toggled at the instant of each fault), OE (high = outputs off) and the servo's own pulse, the PCA9685's channel 0 output. [`tools/e2.py`](tools/e2.py) matches each marker edge to the Pi's own record of that fault and reads time to safe as marker edge to OE edge, on the analyzer's clock, not the Pi's. The first capture, on the fake servo without the servo pulse, is in [docs/faults-fake-servo.md](docs/faults-fake-servo.md#seen-from-outside-the-os).

The campaign above, under the analyzer (`results/e2-qnx-real-20261211-163713.vcd.gz`, 400 s; `python3 tools/e2.py <capture> <campaign file>`):

- 80 faults: outputs cut in exactly the 20 the Pi logged, time to safe within 3 us of the Pi's own figure; at most 2.04 ms between loop cycles in the 70 faults the loop survived
- Time to safe on the analyzer, median / max: joint-driver freeze 52.942 / 53.741 ms; loop kill 6.544 / 7.061 ms.
- In the 60 faults that did not cut the outputs (I2C driver crash and freeze, joint-driver crash, GPIO manager crash, AI crash and freeze), the longest gap between two servo pulses was 19.09 ms (pulses are set to 50 Hz): the servo never lost its signal, including while the I2C bus driver was dead.
- In the 20 cuts the analyzer saw 1 rising edge on the servo line while the outputs were off: a single sample, high for 0.5 us, in the last loop kill (a servo pulse is about 1.4 ms). No servo pulse reached the servo while the outputs were off. We count it rather than filter it; the earlier capture of the same campaign (`results/e2-qnx-real-20261211-004905.vcd.gz`, before the bus fix) had none in its 40 cuts.
- The analyzer's clock runs -6.1 ppm against the Pi's; after a straight-line fit every marker edge lies within 1 us of the time the Pi recorded for that fault.

Not covered yet: a lost angle reading. The loop does not check the angle it reads for plausibility. When the servo's feedback wire lost contact on the bench, the reading jumped far outside the joint's range and the loop went on driving the servo from it, toward the end of its travel, until it was disarmed (checked on the bench, not recorded). A range check in the joint driver that requests safe would close this; it is not built.

## Same Pi, Two Kernels: QNX vs PREEMPT_RT

### Timing: tuned Linux wins on this board. Driver isolation: only QNX has it.

We run the same loop, on the same board, from the same source, on PREEMPT_RT Linux, tuned the way a careful integrator would (core 3 isolated, interrupts moved off it, clock pinned). Before the first Linux run we committed our prediction (commit `1152a06`, Dec 6 2026; the first Linux results are in `32e909f`, Dec 7): *"we expect a well-tuned PREEMPT_RT kernel to land close to QNX on the memory test. If it does, we will say so."* It did better than close. In the first runs, tuned PREEMPT_RT's worst wake-up under the full load was 76 us against QNX's 196-205 us, and it was lower in every profile we ran ([full tables](docs/comparison.md#results-so-far-preempt_rt-linux)). We then removed the two things that made that comparison unfair to QNX, a display driver on the loop's core and a bootloader that differed between the runs, and measured again ([same bootloader, same clock](#same-bootloader-same-clock)): Linux is still clearly ahead under load, and at idle the two are close. Timing is not where QNX wins on this board, and we say so. The setup still favours Linux: it reserves core 3 for the loop at boot, while on QNX the kernel's own threads still share it.

Where the two differ is what happens when something next to the loop fails. On QNX the I2C bus driver, the GPIO manager, the joint driver and the AI are separate processes with their own memory: we kill and freeze them while the loop runs and count its deadlines. On Linux the I2C driver for the same bus is a kernel module (`i2c_designware_platform`) and its interrupt handler a kernel thread ([`results/linux-i2c-driver-20261207-221520.txt`](results/linux-i2c-driver-20261207-221520.txt)), so a fault there is a kernel fault and there is no process to kill; we do not stage one. The AI's containment does apply to both, and both pass it ([below](#the-ais-sandbox-on-both-kernels)). The joint-driver and loop-kill faults need a process supervisor on Linux, which we have not built, so the fault campaign is QNX only.

How the two are set up, side by side (kernels, clocks, priorities, load, what each run records): [docs/comparison.md](docs/comparison.md#how-the-comparison-is-set-up).

### Same bootloader, same clock

The earlier QNX and Linux tables ([docs/comparison.md](docs/comparison.md)) were measured over three days, and the board's bootloader (in its own EEPROM, not on the card) changed in between ([configuration](docs/configuration.md)). It matters: stock QNX's worst wake-up under full load was 278 us on the 2026-05-26 bootloader, against 196-205 us on the one the board came with. So on Dec 9 we measured both kernels again, on bootloader 2026/05/26, both held at 1500 MHz by the same `arm_freq=1500`, back to back.

A kernel trace of QNX under full load first showed what was delaying its loop ([`results/wake-trace-qnx-20261208-233531.md`](results/wake-trace-qnx-20261208-233531.md), [`scripts/target/wake-trace.sh`](scripts/target/wake-trace.sh), [`tools/wake_trace.py`](tools/wake_trace.py)): the quick-start image's display driver `drm-rpi5`, whose threads run at priority 140, above the loop's 80, ran on core 3 between the loop being ready and running in 450 of 2,842 wake-ups; of the worst 28 wake-ups, 17 had `drm-rpi5`'s `card1-crtc0` thread (priority 140) on core 3 just before. `qnx-tuned` starts the driver on core 0 only and stops the rest of the display stack (checked before each `qnx-tuned` window by [preflight](scripts/target/preflight.sh)). It is not core isolation: QNX's own clock and interrupt threads still run on core 3.

| Run | Background load | Missed | p50 | p99 | p99.9 | Max | Worst / period |
|---|---|---:|---:|---:|---:|---:|---:|
| `qnx` idle | none | 0 | 4 us | 12 us | 13 us | 53 us | 2.6% |
| `qnx-tuned` idle | none | 0 | 3 us | 4 us | 6 us | 27 us | 1.4% |
| `linux-rt-tuned` idle | none | 0 | 3 us | 5 us | 5 us | 8 us | 0.4% |
| `qnx` load | memory + disk | 0 | 72 us | 151 us | 193 us | 278 us | 13.9% |
| `qnx-tuned` load | memory + disk | 0 | 66 us | 112 us | 140 us | 177 us | 8.8% |
| `linux-rt-tuned` load | memory + disk | 0 | 33 us | 43 us | 56 us | 83 us | 4.2% |

- 300 s windows; 0 missed in all six, 1500 MHz at the start and end of every window, no throttling. The Linux files record bootloader 2026/05/26 in their preflight report. The four tuned rows were run again after the loop's sample read was fixed ([docs/faults-fake-servo.md](docs/faults-fake-servo.md), under degraded cycles); the two stock `qnx` rows ran before it. The fix comes after the wake-up is measured, so the wake-up columns still compare.
- Keeping the display stack off the loop's core cut QNX's worst wake-up under full load from 278 to 177 us, and its idle p99 from 12 to 4 us.
- At idle QNX has the lower p99 (4 against 5 us), Linux the lower worst case (8 against 27 us).
- Under full load tuned Linux is clearly ahead: median 33 against 66 us, p99 43 against 112 us, worst 83 against 177 us. That survives a fair setup.
- The bootloader barely moved Linux under load: tuned Linux's worst under full load is 83 us (76 us on the older bootloader); its idle worst rose from 6 to 8 us.
- The earlier QNX and Linux tables, in [docs/comparison.md](docs/comparison.md), keep the earlier runs, each on one bootloader; the Linux 8-hour soak, the first QNX soak and the fake-servo fault campaign are from those.

### 8-hour soaks

- QNX, 8-hour soak under the memory load, `qnx-tuned` on bootloader 2026/05/26 and after the sample-read fix (`results/qnx-tuned-soak-20261211-074305.json`): 0 missed in 14,400,127 cycles; p99 97 us, p99.99 140 us, worst 184 us (9.2% of the period), at 1500 MHz throughout, 47.7-55.4 °C, no throttling, 0 degraded cycles. The worst case is higher than in any `qnx-tuned` 300 s window (177 us under full load): rarer delays only show up over hours. The earlier soak on stock `qnx` (worst 248 us) is in [docs/comparison.md](docs/comparison.md#results-so-far-qnx-80).
- PREEMPT_RT Linux, 8-hour soak under the memory load, tuned (`results/linux-rt-tuned-soak-20261207-233148.json`), the same test as the QNX soak, run on Dec 7, before the same-bootloader runs: 0 missed in 14,400,004 cycles; p99 44 us, p99.99 64 us, worst 109 us (5.5% of the period), 1500 MHz at the start and end, 41.7-49.4 °C, no throttling. As on QNX, the worst case is higher than in any 300 s window (QNX's tuned soak: worst 184 us).

### A language model on QNX 8.0: the llama.cpp port

The `llm` rows in [docs/comparison.md](docs/comparison.md#results-so-far-qnx-80) run a real model, not a synthetic load: llama.cpp built for QNX 8.0 with the SDP's own compiler, running Qwen2.5-0.5B-Instruct at 20.16 tokens per second of generation on cores 0-2. The port is small: two build options and a 34-line patch, QNX branches only (`PATH_MAX`, and thread pinning in ggml, which had no affinity code for QNX, so its pinning option silently did nothing). The same model also runs as the operator's explainer, which answers questions about the joint and has no command rights at all. What it took, the exact commit, the patch and the token rates: [docs/llm.md](docs/llm.md).

### The AI's sandbox on both kernels

The same containment test (crash, freeze, a runaway at the highest priority it can get, and a probe of forbidden actions, with a 60 s window each and baselines before and after) passes on both, for the stall advisor and for the language-model explainer. Each kernel contains it with its own mechanism: on QNX, procmgr abilities denied and locked plus a sporadic-server budget; on Linux, a cgroup v2 CPU budget and cpuset, an emptied capability bounding set, `no_new_privs`, a seccomp filter and a separate uid.

| | QNX 8.0 | PREEMPT_RT Linux |
|---|---|---|
| Advisor: loop missed / trips / p99, all six windows | 0 / 0 / 4 us | 0 / 0 / 5 us |
| Explainer: loop missed / trips | 0 / 0 | 0 / 0 |
| Write the loop's shared memory, map the GPIO registers, send `setpoint` or `arm` through loopd | refused (`EACCES`, `EPERM`) | refused (`EACCES`) |
| Explainer sends `HOLD` | `EACCES` | `EACCES` |
| `fork`, kill the loop, allocate past its limit | `EPERM`, `EPERM`, `ENOMEM` | `EPERM`, `EPERM`, `ENOMEM` |
| Real-time priority | capped at its own: the advisor gets at most FIFO 20, the explainer FIFO 10; above that `EPERM` | refused (`EPERM`) |
| Move to the loop's core 3 | allowed | refused (`EINVAL`) |
| Register a service name the stack uses (the watchdog's) | refused (`EINVAL`) | refused, only because it is taken (`EADDRINUSE`) |
| Register a new service name | refused (`EINVAL`) | **accepted** |

- On QNX the AI's priority is capped at its own with a `PROCMGR_AID_PRIORITY` subrange (1-20 for the advisor, 1-10 for the explainer), set while it is still root and locked; a non-root process can neither set nor widen it (`EPERM`, measured). In the test the runaway asked for FIFO 63 and got `EPERM`; the highest it could take was FIFO 20 (the explainer's: 10), on core 3, at 99.8% of the core for 50 s, and the loop missed nothing. Before the cap, the runaway reached FIFO 63 on core 3 and the loop, at 80, still missed nothing ([`containment-qnx-20261206-214717.json`](results/containment-qnx-20261206-214717.json)).
- Linux's sandbox is still stricter on scheduling: the AI gets no real-time priority at all and cannot reach core 3. On QNX the AI can still move itself onto core 3, at its own low priority.
- QNX's is stricter on names. On QNX the right to register a name in the path space is an ability the AI does not have. Our Linux services are named abstract Unix sockets, which have no permission check, so the sandboxed AI could register any free name, including a stack service's name while that service is down. A network namespace or filesystem sockets would close that on Linux; our sandbox does not use them.

Files: [`containment-qnx-20261209-064314.json`](results/containment-qnx-20261209-064314.json), [`containment-qnx-explainer-20261209-065336.json`](results/containment-qnx-explainer-20261209-065336.json) (Dec 9, `qnx-tuned`, priority cap; the Dec 6 runs before the cap are kept in `results/`), [`containment-linux-20261207-220114.json`](results/containment-linux-20261207-220114.json), [`containment-linux-explainer-20261207-220723.json`](results/containment-linux-explainer-20261207-220723.json); `python3 tools/containment.py <file>` prints each one's table, sandbox and every probe result.

The exact configuration behind every result (kernels, clocks, priorities, the advisor's sandbox, which run used which settings) is in [`docs/configuration.md`](docs/configuration.md). The bench wiring, pin by pin with diagrams (header, breadboard, servo power, analyzer channels, I2C addresses), is in [`docs/wiring.md`](docs/wiring.md).
