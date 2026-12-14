# No Second Board

**An AI and a safety-critical control loop sharing one Raspberry Pi 5, with measured freedom from interference on QNX 8.0.**

QNX Global Hackathon entry (Robotics & Medical).

**Demo video (2:59, every run live on the Pi):** https://youtu.be/DDnMApylLYU

> **Results at a glance** (QNX 8.0, Raspberry Pi 5, fake servo unless marked real joint, every figure from a file in [`results/`](results/))
> - **8 hours under memory load: 0 missed deadlines in 14,400,127 cycles** of the 500 Hz loop.
> - **80 injected faults** (I2C bus driver, GPIO manager, joint driver, AI advisor, the loop itself): **0 missed deadlines in the 70 the loop survived**. The same on the [real joint](#fault-campaign-on-the-real-joint-qnx-80), where a crashed or frozen I2C bus driver is restarted without cutting the outputs.
> - **Outputs cut in exactly the faults that called for it**, checked by a logic analyzer outside the OS against the Pi's own time to safe, per campaign: fake servo, 80 faults, 20 cuts, within 2 us. Real joint, 80 faults, 20 cuts, within 3 us. Real joint, a lost angle reading, 10 faults, 10 cuts, within 3 us.
> - **A real language model generating text beside the loop: 0 missed** in three 300 s windows.
> - **On the real joint, held back by hand: 10 of 10 trials alarmed and held**, and 5 of 5 recording-confirmed onsets caught 17-38 ms after onset (second servo, 9 of 9 on the first). The loop took every `HOLD` it sent. With no hand for ten minutes it raised 1 false alarm (`power_lost`, on a slow move) ([below](#the-ai-on-the-real-joint-qnx-80)).
> - **A lost angle reading cuts the outputs**: jointd rejects implausible readings and 5 in a row trip. 10 of 10 injected on the real joint cut in 6.393 / 7.213 ms (median / max, analyzer), and a feedback wire pulled by hand on the bench tripped the same way ([below](#a-lost-angle-reading)).
> - **The AI's sandbox: 0 missed, 0 trips** while it crashes, freezes and spins at the highest priority it can get, which QNX caps at the AI's own (FIFO 20). 15 of its 17 probe attempts refused, the other 2 (its own priority, and moving onto core 3) allowed by design.
> - **Honest comparison**, same board, bootloader and clock: tuned PREEMPT_RT Linux has the lower worst-case wake-up under full load (83 us against QNX's 177 us) and at idle (worst 8 against 27 us). Idle p99 is close (4 us on QNX, 5 us on Linux). On Linux the I2C bus driver is part of the kernel; a crash or hang in it is a kernel fault, not something the loop can be shielded from.

## See it run

Live runs on the bench, cut from the [demo video](https://youtu.be/DDnMApylLYU). Each links to the results file of the run it shows.

<table>
<tr><td width="50%"><img src="docs/media/hand-pen.gif" alt="hand-pen"><br><sub><b>The AI on the real joint.</b> A pen stops the arm. The AI raises the alarm and asks the loop to hold, and the loop takes it. <a href="results/detect-qnx-real-20261212-171711.log">run</a></sub></td><td width="50%"><img src="docs/media/i2c-crash.gif" alt="i2c-crash"><br><sub><b>The I2C bus driver, crashed and frozen</b> while the real arm holds: restarted in milliseconds, outputs never cut, 0 missed. <a href="results/faults-qnx-real-20261212-074118.json">run</a></sub></td></tr>
<tr><td width="50%"><img src="docs/media/loop-kill.gif" alt="loop-kill"><br><sub><b>The loop itself killed:</b> a separate watchdog cuts the outputs, and a restarted loop never re-arms them by itself. <a href="results/faults-qnx-real-20261212-080623.json">run</a></sub></td><td width="50%"><img src="docs/media/ai-attacks.gif" alt="ai-attacks"><br><sub><b>The AI attacks the loop</b> (sped up, simulated joint): crash, freeze, runaway, 17 forbidden actions. The loop misses nothing. <a href="results/containment-qnx-20261212-174919.json">run</a></sub></td></tr>
<tr><td width="50%"><img src="docs/media/llm-beside-loop.gif" alt="llm-beside-loop"><br><sub><b>A language model on the same chip</b> (sped up, simulated joint): llama.cpp on cores 0-2, the loop on core 3. <a href="results/qnx-tuned-llm-20261212-192049.json">run</a></sub></td><td width="50%"><img src="docs/media/linux-vs-qnx.gif" alt="linux-vs-qnx"><br><sub><b>The same Pi on tuned PREEMPT_RT Linux</b> (sped up, simulated joint): Linux wins on wake-up times. Only QNX restarts a crashed driver. <a href="results/linux-rt-tuned-load-20261212-142210.json">run</a></sub></td></tr>
</table>

<p align="center"><img src="docs/media/card-swap.gif" alt="card swap" width="420"><br><sub><b>Same Pi, two kernels:</b> the QNX card out, the Linux card in. The same board runs both.</sub></p>

## Why this needs QNX

Three things the design relies on that the kernel provides, each measured here:

- **A crashed bus driver is a restart, not a kernel fault.** The I2C bus driver that carries the joint's angle and current (`i2c-dwc-rpi5`) is an ordinary process. On the real joint we crashed and froze it 20 times while the arm held: it was restarted each time and the outputs stayed on. In the 60 faults of that campaign that did not cut the outputs, the longest gap between two servo pulses on the logic analyzer was 19.09 ms (pulses are set to 50 Hz): the servo never lost its signal ([below](#fault-campaign-on-the-real-joint-qnx-80)). On Linux this driver is part of the kernel; a crash or hang in it is a kernel fault, not something the loop can be shielded from.
- **The AI cannot borrow priority through a server.** loopd serves each request at the client's priority: the kernel trace shows loopd's thread at 20 while serving the advisor (its own priority) and at 50 for a priority-50 client ([`results/pi-trace-qnx-20261206-142443.md`](results/pi-trace-qnx-20261206-142443.md)).
- **Registering a service name is an ability.** The sandboxed AI's attempt to register a new service name is refused on QNX (`EINVAL`). On Linux the same sandbox accepted it ([below](#the-ais-sandbox-on-both-kernels)).

<p align="center"><img src="docs/media/qnx-vs-linux-driver.jpg" alt="" width="640"><br><sub>The same driver on the two kernels. On QNX it is a process the loop survives losing, on Linux it is part of the kernel.</sub></p>

Tuned Linux has the better wake-up times on this board. See [below](#same-pi-two-kernels-qnx-vs-preempt_rt).

## QNX features used

- **Our own SLM instance** supervises every component, including the BSP's I2C bus driver, and restarts whatever dies: [`scripts/target/sp2k-slm.xml`](scripts/target/sp2k-slm.xml).
- **A resource manager:** loopd serves `/dev/loop/*`, the AI's only door to the loop: [`src/loopd_qnx.c`](src/loopd_qnx.c).
- **Message passing, served at the client's priority:** the kernel trace shows loopd's thread at the priority of the client it serves: [`results/pi-trace-qnx-20261206-142443.md`](results/pi-trace-qnx-20261206-142443.md).
- **procmgr abilities, denied and locked,** including a `PROCMGR_AID_PRIORITY` subrange that caps the AI at its own priority: [`src/os_qnx.c`](src/os_qnx.c#L280-L316).
- **A `SCHED_SPORADIC` budget** for the AI's CPU time: [`src/os_qnx.c`](src/os_qnx.c#L252-L270).
- **Runmasks** place each component on its core with `ThreadCtl`: [`src/os_qnx.c`](src/os_qnx.c#L150-L160).
- **Pulses:** the loop's 500 Hz tick is a timer pulse, and events between processes are pulses: [`src/os_qnx.c`](src/os_qnx.c#L30-L50).
- **tracelogger:** the kernel trace that found the display driver on the loop's core: [`results/wake-trace-qnx-20261208-233531.md`](results/wake-trace-qnx-20261208-233531.md).
- **llama.cpp built with the SDP's compiler**, with two build options and a 34-line patch: [docs/llm.md](docs/llm.md).

## The problem

A robot-arm maker wants to add an AI stall detector to its arm controller: a model that learns how much current each joint normally draws and notices when the arm pushes against something it shouldn't. Its safety assessor asks the obvious question: what stops the AI from disturbing the control loop that keeps the arm safe? A crash, a hang, a thread that never yields, a stray write into the loop's memory, a flood of commands.

Today the safe answer is a second board. The AI runs on its own computer, the controller is left untouched, and the assessor only has to look at the link between them. That costs a board, the link, and a second software stack to build and maintain.

This project is the evidence for leaving the second board out. The AI ([`ai_advisor`](src/ai_advisor.c)) and a 500 Hz joint control loop share one Pi 5 on QNX 8.0. We try every way we can find to make the AI, or the drivers around the loop, interfere with it, and we measure the loop: from inside, and from outside the OS with a logic analyzer on its output pins.

## The stack

One Pi 5, one SLM instance of ours supervising every component. Solid arrows are the only command paths. The AI's only way to the joint is a rate-limited `HOLD` or a `BACKOFF` of at most 5 degrees, through loopd.

```mermaid
flowchart LR
  adv["ai_advisor<br/>uid 5210, FIFO 1-20 (capped), core 0<br/>sandboxed"]
  exp["llm_explainer<br/>uid 5220, FIFO 1-10<br/>no command rights"]
  ld["loopd<br/>root, FIFO 65, core 0<br/>/dev/loop/*"]
  loop["control_loop<br/>root, FIFO 80, core 3<br/>500 Hz"]
  wd["watchdog<br/>root, FIFO 81, core 2"]
  jd["jointd<br/>root, FIFO 70, core 1<br/>angle check"]
  i2c["i2c-dwc-rpi5 (bus 1)<br/>root, serves at its client's priority"]
  gpio["rpi_gpio<br/>uid 522"]
  chips["PCA9685 · ADS1115 · INA219"]
  oe["PCA9685 OE pin<br/>RP1 registers"]
  slm["our SLM instance<br/>restarts whatever dies"]
  adv -- "HOLD / BACKOFF ≤ 5°, rate-limited" --> ld
  exp -. "reads status (read-only shared memory)" .-> loop
  ld -- "setpoint (/sp2k_setpoint)" --> loop
  ld -- "arm request" --> wd
  jd -- "angle, current, angle_implausible (/sp2k_samples)" --> loop
  loop -- "servo target (/sp2k_commands)" --> jd
  loop -- "heartbeat every cycle, safe request + reason" --> wd
  jd -- "/dev/i2c1" --> i2c
  i2c --> chips
  wd -- "OE high = outputs off" --> oe
  slm -.- i2c
  slm -.- gpio
  slm -.- wd
  slm -.- ld
  slm -.- jd
  slm -.- adv
  slm -.- loop
```

Each shared-memory object has one writer. Every other process maps it read-only ([`include/ul_shm.h`](include/ul_shm.h)). The watchdog drives OE through RP1's registers, so the cut uses neither the I2C bus nor any driver process. `rpi_gpio` (the BSP's GPIO manager) is not on any of these paths. It is supervised and faulted because it shares the board. Priorities, cores and the sandbox in full: [docs/configuration.md](docs/configuration.md).

## The evidence, as an assessor would ask for it

The assessor is asking for non-interference in the IEC 61508 sense (part 3, Annex F: software elements of different integrity on one computer): evidence that a less trusted component (the AI) cannot cause a failure of a safety-relevant one (the loop) through timing and execution, through memory, or through the information it sends. For industrial robots, ISO 10218 points safety functions to ISO 13849 or IEC 62061, the machinery standard built on IEC 61508. Automotive's ISO 26262 calls the same idea freedom from interference. Each row is a test we run and a file you can check.

*Measured on QNX 8.0 with the fake servo. The AI on the real joint is [its own section](#the-ai-on-the-real-joint-qnx-80). The file behind every number, row by row: [docs/evidence.md](docs/evidence.md).*

| Interference the assessor worries about | How it is contained on QNX | Evidence | Result |
|---|---|---|---|
| **Timing:** the AI crashes, hangs or spins at the highest priority it can get | the loop runs at priority 80. The AI is non-root, held to priorities 1-20 (its own) by a locked procmgr ability, with a CPU budget | [containment test](scripts/target/containment-test.sh): crash, freeze, runaway, probe | 0 missed, 0 trips in 6 windows of 60 s. P99 wake-up 4 us in every window, with and without a fault |
| **Timing:** the drivers around the loop crash or hang (I2C bus, GPIO, joint driver) | each is an ordinary process, restarted by our own SLM instance | [fault campaign](scripts/target/fault-campaign.sh) | 50 driver faults, 0 missed deadlines |
| **Timing, seen from outside the OS** | the same fault campaign, recorded by a logic analyzer on the loop's timing pin, the fault marker and OE | [capture](scripts/e2-capture.sh), [`tools/e2.py`](tools/e2.py) | Fake servo, 80 faults: outputs cut in exactly the 20 the Pi logged, time to safe within 2 us of the Pi's own figure. At most 2.04 ms between loop cycles in the 70 faults the loop survived. On the real joint: 20 of 20 cuts as logged. No servo pulse while the outputs were off (one 0.5 us blip) |
| **Memory:** the AI writes to the loop's shared memory or maps the hardware registers | read-only mappings, its own uid, abilities denied and locked | sandbox probe: each forbidden action and the exact error it got | 15 of 17 refused, each with its exact error. The other 2 (FIFO 20, its own priority, and moving onto core 3) are allowed by design and cost the loop nothing measurable |
| **Information:** the AI sends bad or too many commands | its only output is `HOLD` or a `BACKOFF` of at most 5 degrees, through loopd, rate-limited | [access test](scripts/target/access-test.sh) | 28 of 28 access checks and 8 of 8 command-limit checks as specified. A burst of 30 requests: 3 accepted, 27 `EAGAIN` |
| **Information:** a language model that explains the joint's state to the operator | no command rights at all: its group is accepted by no loopd node | containment test with the explainer: crash, freeze, runaway, probe | 0 missed, 0 trips in 6 windows. `HOLD` refused with `EACCES` |
| **Information:** the AI's requests run loopd at high priority | QNX runs loopd's thread at the client's priority | [kernel trace](scripts/pi-trace.sh) | loopd ran at 20, the AI's own priority, while serving it (at 50 for a priority-50 client) |
| **The loop itself fails** | a separate watchdog cuts the outputs when its heartbeat stops | fault campaign, `control_loop kill` | outputs cut within 7.1 ms, 10 of 10 |
| **Information from the sensor:** the joint's angle reading is lost or implausible (real joint) | jointd rejects a reading outside the servo's travel or an impossible jump. 5 in a row and the loop requests safe ([`angle_check.h`](include/angle_check.h)) | fault campaign, `jointd sensor_implausible`, under the logic analyzer. A wire pulled by hand | 10 of 10 cut (`angle_implausible`), 6.393 / 7.213 ms on the analyzer, 0 missed. The pulled wire tripped too, no servo pulse after the cut |

## The AI on the real joint: QNX 8.0

The joint is a feedback servo on the bench ([docs/wiring.md](docs/wiring.md)): the loop drives it through the PCA9685, reads its angle from the servo's own pot through the ADS1115 and its current through the INA219. The advisor learns how much current each angle normally draws, then watches for the arm pushing against something.

[`scripts/target/detect-trials.sh`](scripts/target/detect-trials.sh) first runs the arm through holds and ramps with no hand near it, then 10 times moves it from 40 to 140 degrees while the operator holds something in its path by hand at about 100. [`tools/detect_trials.py`](tools/detect_trials.py) reads the advisor's log and the 1 kHz recording of the joint. Time to detect needs an onset that does not come from the advisor: the first moment the recording shows the arm held back, i.e. it lags its reference by more than the clean phase's worst lag for 20 ms. A trial with no such onset is not counted either way.

<p align="center"><img src="docs/media/hand-trial.gif" alt="" width="720"><br><sub>A hand trial live: the AI's alarm, its <code>HOLD</code> and <code>BACKOFF</code> taken by the loop, the obstacle cleared, the next trial. <a href="results/detect-qnx-real-20261212-171711.log">run</a></sub></p>

**Held back by hand, second servo** (Dec 11, [`results/detect-qnx-real-20261211-224358.log`](results/detect-qnx-real-20261211-224358.log) and the `.csv` beside it):

- No hand: 0 false alarms in 50 s.
- With a hand: in all 10 of 10 trials the advisor raised an alarm (`obstruction` 8, `stall` 2) and sent `HOLD`, and loopd took it.
- The onset threshold was 8.5 degrees. The recording shows that onset in 5 trials. The advisor caught 5 of 5, 17 to 38 ms after that onset (median 23 ms), and the loop's target became where the arm was, 89.7 to 96.5 degrees, instead of 140.
- In trials 1, 2, 3, 6, 10 the arm lagged by more than the threshold for at most 9 ms at a time, so the recording shows no onset and they are not counted.
- loopd refused none of the advisor's advice in this run.

**The rest of the history**, in three lines:

- With no hand for ten minutes, the second servo raised 1 false alarm (`power_lost`, on a slow move). The threshold was not changed to hide it.
- The first servo caught 9 of 9 recording-confirmed onsets before it started hunting around its holds on Dec 11 and was replaced. The cause of the hunting is not established.
- Every other run is kept, with why it is or is not used (the other hand runs, the horn re-seat, a run spoiled by a second copy of the advisor): [docs/ai-real-joint.md](docs/ai-real-joint.md).

## Fault campaign on the real joint: QNX 8.0

80 scripted faults (10 rounds of 8) while the loop runs armed, with the arm live on the servo, one at a time, each marked on the marker pin. A crash is `SIGSEGV`, a kill `SIGKILL`. A freeze is `SIGSTOP` held 500 ms and then ended with `SIGKILL` (nothing restarts a hung process by itself). Our own SLM instance restarts whatever died, including the AI advisor. [`scripts/target/fault-campaign.sh`](scripts/target/fault-campaign.sh) runs it. The same campaign on the fake servo, its table and its logic-analyzer capture: [docs/faults-fake-servo.md](docs/faults-fake-servo.md).

Dec 11, the arm holding at 90 degrees, recorded by the logic analyzer below ([`results/faults-qnx-real-20261211-163713.json`](results/faults-qnx-real-20261211-163713.json), `python3 tools/faults.py <file>`): 0 missed deadlines in the 70 faults the loop survived. The advisor came back sandboxed at all 20 of its restarts.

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
| jointd sensor_implausible (Dec 13, [own run](#a-lost-angle-reading)) | 10 | 0 | 10 of 10 (angle_implausible) | 6.4 / 7.2 | 2.0 / 4.0 | 0 |

<p align="center"><img src="docs/media/trace-i2c-crash.svg" alt=""><br><sub>One of the I2C bus-driver crashes above, on the logic analyzer: the loop's cycles and the servo's pulses carry straight through it and the outputs stay on.</sub></p>

- The I2C bus driver carries the joint's angle and current, and it is an ordinary process: crashed or frozen, it is restarted in a few milliseconds and the joint never stops. The joint driver retries on every sample while the bus driver is gone, and our SLM starts the bus driver through [`i2c_recover`](src/i2c_recover_main.c): a driver killed mid-transfer leaves the Pi 5's I2C controller enabled with the transfer still open, and the next driver cannot disable it and never comes up. `i2c_recover` aborts and disables the controller first, as Linux's DesignWare driver does, then starts the driver. Its log ([`results/i2c-recover-qnx-real-20261211-163553.log`](results/i2c-recover-qnx-real-20261211-163553.log)), over the 40 bus-driver starts after a fault in an I2C-only run and this campaign: the controller was still busy at 32 and was freed every time. The bus lines were never held low.
- Before that fix (Dec 11, [`results/faults-qnx-real-20261211-003217.json`](results/faults-qnx-real-20261211-003217.json)), the I2C faults cut the outputs in 20 of 20, with 0 missed: the joint driver waited 100 ms before reconnecting, so its samples stopped long enough for the loop's 50 ms rule (25 missing samples in a row) to ask for safe outputs.
- A frozen joint driver still cuts the outputs by that rule (about 53 ms): the loop holds its last command and keeps every deadline. The AI advisor's crash and freeze leave the loop untouched: 0 missed, outputs never cut.

### Seen from outside the OS

A logic analyzer at 2 MHz records the loop's timing pin (high while a cycle works), the fault marker (toggled at the instant of each fault), OE (high = outputs off) and the servo's own pulse, the PCA9685's channel 0 output. [`tools/e2.py`](tools/e2.py) matches each marker edge to the Pi's own record of that fault and reads time to safe as marker edge to OE edge, on the analyzer's clock, not the Pi's. The first capture, on the fake servo without the servo pulse, is in [docs/faults-fake-servo.md](docs/faults-fake-servo.md#seen-from-outside-the-os).

<p align="center"><img src="docs/media/trace-loop-kill.svg" alt=""><br><sub>A loop kill from the campaign above: the loop stops, the watchdog cuts the outputs and no servo pulse follows. The restarted loop's cycles resume, the outputs stay off until a re-arm.</sub></p>

The campaign above, under the analyzer (`results/e2-qnx-real-20261211-163713.vcd.gz`, 400 s, `python3 tools/e2.py <capture> <campaign file>`):

- 80 faults: outputs cut in exactly the 20 the Pi logged, time to safe within 3 us of the Pi's own figure. At most 2.04 ms between loop cycles in the 70 faults the loop survived
- Time to safe on the analyzer, median / max: joint-driver freeze 52.942 / 53.741 ms. Loop kill 6.544 / 7.061 ms.
- In the 60 faults that did not cut the outputs (I2C driver crash and freeze, joint-driver crash, GPIO manager crash, AI crash and freeze), the longest gap between two servo pulses was 19.09 ms (pulses are set to 50 Hz): the servo never lost its signal, including while the I2C bus driver was dead.
- In the 20 cuts the analyzer saw 1 rising edge on the servo line while the outputs were off: a single sample, high for 0.5 us, in the last loop kill (a servo pulse is about 1.4 ms). No servo pulse reached the servo while the outputs were off. We count it rather than filter it. The earlier capture of the same campaign (`results/e2-qnx-real-20261211-004905.vcd.gz`, before the bus fix) had none in its 40 cuts.
- The analyzer's clock runs -6.1 ppm against the Pi's. After a straight-line fit every marker edge lies within 1 us of the time the Pi recorded for that fault (where the fault instants fall, which is what lets the two clocks be compared, the time-to-safe agreement is the 3 us above).

### A lost angle reading

jointd checks every angle reading before it publishes it ([`include/angle_check.h`](include/angle_check.h), host-tested in [`tests/test_angle_check.c`](tests/test_angle_check.c)): a reading more than 10 degrees outside the servo's 0-180 degree travel, or further from the last plausible reading than 20 degrees plus 1000 degrees per second of elapsed time, is not published, and 5 in a row (5.8 ms of readings) raise `angle_implausible`. The loop then requests the safe state with that reason and the watchdog cuts the outputs. The jump limits are wide because the real reading jumps by several degrees from one sample to the next while the servo drives (the replay prints the largest step of each run). [`tools/angle_replay.py`](tools/angle_replay.py) replays the check over every recorded real-joint run and `make test-host` fails if it would trip on any of them.

**Injected, under the logic analyzer** (Dec 13, the arm holding at 90 degrees, [`results/faults-qnx-real-20261213-173037.json`](results/faults-qnx-real-20261213-173037.json), capture `results/e2-qnx-real-20261213-173037.vcd.gz`, `tools/e2.py` output in [`results/e2-qnx-real-20261213-173037.txt`](results/e2-qnx-real-20261213-173037.txt)). The fault is a test hook that exists only in the test build `jointd_test` (the same source compiled with `-DUL_TEST_HOOKS`, production `jointd` has none of it): on a signal, every reading comes out as if the wiper were shorted to ground, for 500 ms.

- 10 faults: outputs cut in exactly the 10 the Pi logged (trip reason `angle_implausible`), time to safe within 3 us of the Pi's own figure. 6.393 / 7.213 ms median / max on the analyzer.
- jointd raised the flag 4.8 to 6.2 ms after the fault. 0 missed deadlines. At most 2.02 ms between loop cycles. No servo pulse started while the outputs were off.

<p align="center"><img src="docs/media/trace-lost-angle.svg" alt=""><br><sub>One of the 10 injected faults: the loop keeps every cycle while jointd rejects the readings, then the outputs are cut and the servo pulses stop.</sub></p>

**A wire pulled by hand** (Dec 13, production `jointd`, the arm armed and holding at 90 degrees, the servo's feedback wire pulled out of the breadboard under the analyzer, [`results/wirepull-qnx-real-20261213-173248.log`](results/wirepull-qnx-real-20261213-173248.log), summary by [`tools/wirepull.py`](tools/wirepull.py) in [`results/wirepull-qnx-real-20261213-173248.txt`](results/wirepull-qnx-real-20261213-173248.txt)):

- The contact flickered as the wire came out: jointd rejected 18 stretches of readings (10 out of range, at about -71 degrees, and 8 implausible jumps), 1234 readings in all. The outputs were cut once (`angle_implausible`, the only trip), no servo pulse started after the cut, and the loop missed 0 deadlines.
- Between the rejected stretches some readings of the loose wire passed the check and were published (jointd logged them as plausible again, at 7.4 and -0.9 degrees among others). By then the outputs were already off and stay off until a re-arm. The check catches a lost reading. It cannot tell a floating wiper that happens to read inside the limits from a real angle.
- The analyzer has no marker for a hand pull, so the time from the pull to the cut is measured on the injected fault above, not here.

## Same Pi, Two Kernels: QNX vs PREEMPT_RT

### Timing: tuned Linux wins on this board. Driver isolation: only QNX has it.

We run the same loop, on the same board, from the same source, on PREEMPT_RT Linux, tuned the way a careful integrator would (core 3 isolated, interrupts moved off it, clock pinned). Before the first Linux run we committed our prediction to this repository (Dec 6 2026, the day before the first Linux results): *"we expect a well-tuned PREEMPT_RT kernel to land close to QNX on the memory test. If it does, we will say so."* It did better than close. In the first runs, tuned PREEMPT_RT's worst wake-up under the full load was 76 us against QNX's 196-205 us, and it was lower in every profile we ran ([full tables](docs/comparison.md#results-so-far-preempt_rt-linux)). We then removed the two things that made that comparison unfair to QNX, a display driver on the loop's core and a bootloader that differed between the runs, and measured again ([same bootloader, same clock](#same-bootloader-same-clock)): Linux is still clearly ahead under load, and at idle the two are close. Timing is not where QNX wins on this board, and we say so. The setup still favours Linux: it reserves core 3 for the loop at boot, while on QNX the kernel's own threads still share it.

Where the two differ is what happens when something next to the loop fails. On QNX the I2C bus driver, the GPIO manager, the joint driver and the AI are separate processes with their own memory: we kill and freeze them while the loop runs and count its deadlines. On Linux the I2C driver for the same bus is a kernel module (`i2c_designware_platform`) and its interrupt handler a kernel thread ([`results/linux-i2c-driver-20261207-221520.txt`](results/linux-i2c-driver-20261207-221520.txt)), so a fault there is a kernel fault and there is no process to kill. We do not stage one. The AI's containment does apply to both, and both pass it ([below](#the-ais-sandbox-on-both-kernels)). The joint-driver and loop-kill faults need a process supervisor on Linux, which we have not built, so the fault campaign is QNX only.

How the two are set up, side by side (kernels, clocks, priorities, load, what each run records): [docs/comparison.md](docs/comparison.md#how-the-comparison-is-set-up).

<p align="center"><img src="docs/media/linux-run.gif" alt="" width="720"><br><sub>The same loop on tuned PREEMPT_RT Linux, live under full load (sped up, simulated joint). <a href="results/linux-rt-tuned-load-20261212-142210.json">run</a></sub></p>

### Same bootloader, same clock

Both kernels were measured again on Dec 9, back to back, on the same bootloader (2026/05/26) and both held at 1500 MHz by the same `arm_freq=1500`: the board's bootloader, in its own EEPROM, had changed between the earlier runs, and it moved QNX's numbers ([bootloader history](docs/comparison.md#bootloader-history)).

A kernel trace of QNX under full load first showed what was delaying its loop ([`results/wake-trace-qnx-20261208-233531.md`](results/wake-trace-qnx-20261208-233531.md), [`scripts/target/wake-trace.sh`](scripts/target/wake-trace.sh), [`tools/wake_trace.py`](tools/wake_trace.py)): the quick-start image's display driver `drm-rpi5`, whose threads run at priority 140, above the loop's 80, ran on core 3 between the loop being ready and running in 450 of 2,842 wake-ups. Of the worst 28 wake-ups, 17 had `drm-rpi5`'s `card1-crtc0` thread (priority 140) on core 3 just before. `qnx-tuned` starts the driver on core 0 only and stops the rest of the display stack (checked before each `qnx-tuned` window by [preflight](scripts/target/preflight.sh)). It is not core isolation: QNX's own clock and interrupt threads still run on core 3.

| Run | Background load | Missed | p50 | p99 | p99.9 | Max | Worst / period |
|---|---|---:|---:|---:|---:|---:|---:|
| `qnx` idle | none | 0 | 4 us | 12 us | 13 us | 53 us | 2.6% |
| `qnx-tuned` idle | none | 0 | 3 us | 4 us | 6 us | 27 us | 1.4% |
| `linux-rt-tuned` idle | none | 0 | 3 us | 5 us | 5 us | 8 us | 0.4% |
| `qnx` load | memory + disk | 0 | 72 us | 151 us | 193 us | 278 us | 13.9% |
| `qnx-tuned` load | memory + disk | 0 | 66 us | 112 us | 140 us | 177 us | 8.8% |
| `linux-rt-tuned` load | memory + disk | 0 | 33 us | 43 us | 56 us | 83 us | 4.2% |

- 300 s windows. 0 missed in all six, 1500 MHz at the start and end of every window, no throttling. The Linux files record bootloader 2026/05/26 in their preflight report. The four tuned rows were run again after the loop's sample read was fixed ([docs/faults-fake-servo.md](docs/faults-fake-servo.md), under degraded cycles). The two stock `qnx` rows ran before it. The fix comes after the wake-up is measured, so the wake-up columns still compare.
- Keeping the display stack off the loop's core cut QNX's worst wake-up under full load from 278 to 177 us, and its idle p99 from 12 to 4 us.
- At idle QNX has the lower p99 (4 against 5 us), Linux the lower worst case (8 against 27 us).
- Under full load tuned Linux is clearly ahead: median 33 against 66 us, p99 43 against 112 us, worst 83 against 177 us. That survives a fair setup.

### 8-hour soaks

- QNX, 8-hour soak under the memory load, `qnx-tuned` on bootloader 2026/05/26 and after the sample-read fix (`results/qnx-tuned-soak-20261211-074305.json`): 0 missed in 14,400,127 cycles. P99 97 us, p99.99 140 us, worst 184 us (9.2% of the period), at 1500 MHz throughout, 47.7-55.4 °C, no throttling, 0 degraded cycles. The worst case is higher than in any `qnx-tuned` 300 s window (177 us under full load): rarer delays only show up over hours. The earlier soak on stock `qnx` (worst 248 us) is in [docs/comparison.md](docs/comparison.md#results-so-far-qnx-80).
- PREEMPT_RT Linux, 8-hour soak under the memory load, tuned (`results/linux-rt-tuned-soak-20261207-233148.json`), the same test as the QNX soak, run on Dec 7, before the same-bootloader runs: 0 missed in 14,400,004 cycles. P99 44 us, p99.99 64 us, worst 109 us (5.5% of the period), 1500 MHz at the start and end, 41.7-49.4 °C, no throttling. As on QNX, the worst case is higher than in any 300 s window (QNX's tuned soak: worst 184 us).

### A language model on QNX 8.0: the llama.cpp port

The `llm` rows in [docs/comparison.md](docs/comparison.md#results-so-far-qnx-80) run a real model, not a synthetic load: llama.cpp built for QNX 8.0 with the SDP's own compiler, running Qwen2.5-0.5B-Instruct at 20.16 tokens per second of generation on cores 0-2. The port is small: two build options and a 34-line patch, QNX branches only (`PATH_MAX`, and thread pinning in ggml, which had no affinity code for QNX, so its pinning option silently did nothing). The same model also runs as the operator's explainer, which answers questions about the joint and has no command rights at all. What it took, the pinned llama.cpp version, the patch and the token rates: [docs/llm.md](docs/llm.md).

<p align="center"><img src="docs/media/llm-result.gif" alt="" width="720"><br><sub>The model finishing its answer beside the loop, and the window's result (sped up, simulated joint). <a href="results/qnx-tuned-llm-20261212-192049.json">run</a></sub></p>

### The AI's sandbox on both kernels

The same containment test (crash, freeze, a runaway at the highest priority it can get, and a probe of forbidden actions, with a 60 s window each and baselines before and after) passes on both, for the stall advisor and for the language-model explainer. Each kernel contains it with its own mechanism: on QNX, procmgr abilities denied and locked plus a sporadic-server budget. On Linux, a cgroup v2 CPU budget and cpuset, an emptied capability bounding set, `no_new_privs`, a seccomp filter and a separate uid.

<p align="center"><img src="docs/media/ai-sandbox.gif" alt="" width="720"><br><sub>The containment test on QNX: the AI crashed, frozen and run away, then its forbidden actions, each refused with its exact error (sped up, simulated joint). <a href="results/containment-qnx-20261212-174919.json">run</a></sub></p>

| | QNX 8.0 | PREEMPT_RT Linux |
|---|---|---|
| Advisor: loop missed / trips / p99, all six windows | 0 / 0 / 4 us | 0 / 0 / 5 us |
| Explainer: loop missed / trips | 0 / 0 | 0 / 0 |
| Write the loop's shared memory, map the GPIO registers, send `setpoint` or `arm` through loopd | refused (`EACCES`, `EPERM`) | refused (`EACCES`) |
| Explainer sends `HOLD` | `EACCES` | `EACCES` |
| `fork`, kill the loop, allocate past its limit | `EPERM`, `EPERM`, `ENOMEM` | `EPERM`, `EPERM`, `ENOMEM` |
| Real-time priority | capped at its own: the advisor gets at most FIFO 20, the explainer FIFO 10. Above that `EPERM` | refused (`EPERM`) |
| Move to the loop's core 3 | allowed | refused (`EINVAL`) |
| Register a service name the stack uses (the watchdog's) | refused (`EINVAL`) | refused, only because it is taken (`EADDRINUSE`) |
| Register a new service name | refused (`EINVAL`) | **accepted** |

- On QNX the AI's priority is capped at its own with a `PROCMGR_AID_PRIORITY` subrange (1-20 for the advisor, 1-10 for the explainer), set while it is still root and locked. A non-root process can neither set nor widen it (`EPERM`, measured). In the test the runaway asked for FIFO 63 and got `EPERM`. The highest it could take was FIFO 20 (the explainer's: 10), on core 3, at 99.8% of the core for 50 s, and the loop missed nothing. Before the cap, the runaway reached FIFO 63 on core 3 and the loop, at 80, still missed nothing ([`containment-qnx-20261206-214717.json`](results/containment-qnx-20261206-214717.json)).
- Linux's sandbox is still stricter on scheduling: the AI gets no real-time priority at all and cannot reach core 3. On QNX the AI can still move itself onto core 3, at its own low priority.
- QNX's is stricter on names. On QNX the right to register a name in the path space is an ability the AI does not have. Our Linux services are named abstract Unix sockets, which have no permission check, so the sandboxed AI could register any free name, including a stack service's name while that service is down. A network namespace or filesystem sockets would close that on Linux. Our sandbox does not use them.

Files: [`containment-qnx-20261209-064314.json`](results/containment-qnx-20261209-064314.json), [`containment-qnx-explainer-20261209-065336.json`](results/containment-qnx-explainer-20261209-065336.json) (Dec 9, `qnx-tuned`, priority cap, the Dec 6 runs before the cap are kept in `results/`), [`containment-linux-20261207-220114.json`](results/containment-linux-20261207-220114.json), [`containment-linux-explainer-20261207-220723.json`](results/containment-linux-explainer-20261207-220723.json). `python3 tools/containment.py <file>` prints each one's table, sandbox and every probe result.

## Reproduce it

On a Mac or Linux host with Docker and the QNX SDP 8.0 (the `qnx800` image), and a Pi 5 running the QNX 8.0 quick-start image, wired as in [docs/wiring.md](docs/wiring.md):

```sh
make test-host                        # host unit tests, the loop-rules check, the angle replay, every README figure against its file
scripts/build.sh                      # QNX binaries -> build/aarch64le (scripts/build-linux.sh for the Linux card)
scripts/deploy.sh qnxuser@<pi>        # copies them and the target scripts to ~/ul on the Pi
```

On the Pi, as root, from `~/ul`:

```sh
sh slm-start.sh --reload --real       # our SLM instance takes bus 1's driver, rpi_gpio and the stack (needs joint.cal from jointcal)
sh containment-test.sh 60 advisor     # the AI containment test: six 60 s windows (baselines, crash, freeze, runaway, probe)
sh fault-campaign.sh 1 real           # one round of the fault campaign on the real joint
sh compare-run.sh load 300            # one timing window under the memory + SD-card load
```

Each writes a file to `~/ul/results/` (`scripts/fetch-results.sh` copies them back). The tables in this README come from:

| Table | Command |
|---|---|
| Fault campaign | `python3 tools/faults.py results/faults-<...>.json` |
| Seen from outside the OS (with the analyzer: `scripts/e2-capture.sh`) | `python3 tools/e2.py results/e2-<...>.vcd.gz results/faults-<...>.json` |
| The AI's sandbox | `python3 tools/containment.py results/containment-<...>.json` |
| The AI on the real joint | `python3 tools/detect_trials.py results/detect-qnx-real-<...>.log` |
| Timing, QNX against Linux | `python3 tools/compare.py results/<...>.json` |
| Angle check against the recorded runs | `python3 tools/angle_replay.py` |
| The wire pull | `cd tools && python3 wirepull.py ../results/wirepull-<...>.vcd.gz ../results/wirepull-<...>.log` |
| Every figure, with its file | `python3 tools/claims.py --map` ([docs/evidence.md](docs/evidence.md)) |

Without a Pi: `make test-host` and every table command above run on the committed `results/` files.

The exact configuration behind every result (kernels, clocks, priorities, the advisor's sandbox, which run used which settings) is in [`docs/configuration.md`](docs/configuration.md). The bench wiring, pin by pin with diagrams (header, breadboard, servo power, analyzer channels, I2C addresses), is in [`docs/wiring.md`](docs/wiring.md).
