# No Second Board

**An AI and a safety-critical control loop sharing one Raspberry Pi 5, with measured freedom from interference on QNX 8.0.**

QNX Global Hackathon entry (Robotics & Medical). Not a medical device and not certified: an architecture demonstrator.

> **Results at a glance** (QNX 8.0, Raspberry Pi 5, fake servo unless marked real joint; every figure from a file in [`results/`](results/))
> - **8 hours under memory load: 0 missed deadlines in 14,400,094 cycles** of the 500 Hz loop.
> - **80 injected faults** (I2C bus driver, GPIO manager, joint driver, AI advisor, the loop itself): **0 missed deadlines in the 70 the loop survived**; the same on the [real joint](#the-same-campaign-on-the-real-joint), where the I2C faults also cut the outputs.
> - **Outputs cut in exactly the 20 faults that called for it**, and a logic analyzer outside the OS agrees with the Pi's time to safe within 2 us.
> - **A real language model generating text beside the loop: 0 missed** in three 300 s windows.
> - **On the real joint, held back by hand: the AI caught 9 of 9 obstructions the recording confirms**, 17-134 ms after onset, with 0 false alarms in 101 s; the loop took every `HOLD` it sent ([below](#the-ai-on-the-real-joint-qnx-80)).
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
| **Timing, seen from outside the OS** | the same fault campaign, recorded by a logic analyzer on the loop's timing pin, the fault marker and OE | [capture](scripts/e2-capture.sh), [`tools/e2.py`](tools/e2.py) | 80 faults: outputs cut in exactly the 20 the Pi logged, time to safe within 2 us of the Pi's own figure; at most 2.04 ms between loop cycles in the 70 faults the loop survived. On the real joint: 40 of 40 cuts as logged, 0 servo pulses while the outputs were off |
| **Memory:** the AI writes to the loop's shared memory or maps the hardware registers | read-only mappings, its own uid, abilities denied and locked | sandbox probe: each forbidden action and the exact error it got | 15 of 17 refused, each with its exact error; the other 2 (FIFO 20, its own priority, and moving onto core 3) are allowed by design and cost the loop nothing measurable |
| **Information:** the AI sends bad or too many commands | its only output is `HOLD` or a `BACKOFF` of at most 5 degrees, through loopd, rate-limited | [access test](scripts/target/access-test.sh) | 28 of 28 access checks and 8 of 8 command-limit checks as specified; a burst of 30 requests: 3 accepted, 27 `EAGAIN` |
| **Information:** a language model that explains the joint's state to the operator | no command rights at all: its group is accepted by no loopd node | containment test with the explainer: crash, freeze, runaway, probe | 0 missed, 0 trips in 6 windows; `HOLD` refused with `EACCES` |
| **Information:** the AI's requests run loopd at high priority | QNX runs loopd's thread at the client's priority | [kernel trace](scripts/pi-trace.sh) | loopd ran at 20, the AI's own priority, while serving it (at 50 for a priority-50 client) |
| **The loop itself fails** | a separate watchdog cuts the outputs when its heartbeat stops | fault campaign, `control_loop kill` | outputs cut within 7.1 ms, 10 of 10 |

## Same Pi, Two Kernels: QNX vs PREEMPT_RT

### Timing: tuned Linux wins on this board. Driver isolation: only QNX has it.

We run the same loop, on the same board, from the same source, on PREEMPT_RT Linux, tuned the way a careful integrator would (core 3 isolated, interrupts moved off it, clock pinned). Before the first Linux run we committed our prediction (commit `1152a06`, Dec 6 2026; the first Linux results are in `32e909f`, Dec 7): *"we expect a well-tuned PREEMPT_RT kernel to land close to QNX on the memory test. If it does, we will say so."* It did better than close. In the first runs, tuned PREEMPT_RT's worst wake-up under the full load was 76 us against QNX's 196-205 us, and it was lower in every profile we ran ([results below](#results-so-far-preempt_rt-linux)). We then removed the two things that made that comparison unfair to QNX, a display driver on the loop's core and a bootloader that differed between the runs, and measured again ([same bootloader, same clock](#same-bootloader-same-clock)): Linux is still clearly ahead under load, and at idle the two are close. Timing is not where QNX wins on this board, and we say so. The setup still favours Linux: it reserves core 3 for the loop at boot, while on QNX the kernel's own threads still share it.

Where the two differ is what happens when something next to the loop fails. On QNX the I2C bus driver, the GPIO manager, the joint driver and the AI are separate processes with their own memory: we kill and freeze them while the loop runs and count its deadlines. On Linux the I2C driver for the same bus is a kernel module (`i2c_designware_platform`) and its interrupt handler a kernel thread ([`results/linux-i2c-driver-20261207-221520.txt`](results/linux-i2c-driver-20261207-221520.txt)), so a fault there is a kernel fault and there is no process to kill; we do not stage one. The AI's containment does apply to both, and both pass it ([below](#the-ais-sandbox-on-both-kernels)). The joint-driver and loop-kill faults need a process supervisor on Linux, which we have not built, so the fault campaign is QNX only.

### How the comparison is set up

Same board, same source tree (a thin OS layer, `include/os.h`), same loop, same load generator, same harness (`scripts/target/compare-run.sh`). Each side uses its own natural real-time primitive: a timer pulse on a private channel on QNX, `clock_nanosleep(TIMER_ABSTIME)` on Linux.

| | QNX | Linux |
|---|---|---|
| Kernel | QNX 8.0.0 (Raspberry Pi 5 quick-start image) | Raspberry Pi's kernel tree `rpi-6.18.y` (6.18.66), `bcm2712_defconfig` plus `PREEMPT_RT=y`, `NO_HZ_FULL=y`, `RCU_NOCB_CPU=y`, `HZ_1000` ([build script](scripts/linux/build-rt-kernel.sh); the exact commit and `.config` are published with the results) |
| CPU clock | 1500 MHz. QNX does no frequency scaling; on the 2026-05-26 bootloader the firmware otherwise starts it at 2400 MHz, so `config.txt` sets `arm_freq=1500` | 1500 MHz for every run: `performance` governor, min = max = 1500000 kHz (stock Raspberry Pi OS would boost to 2400 MHz); on the 2026-05-26 bootloader that alone left the firmware at 2400 MHz, so `config.txt` also sets `arm_freq=1500`, as on QNX |
| Loop thread | `SCHED_FIFO` priority 80 (above the non-root ceiling of 63), pinned to core 3, memory locked | same |
| Modes | `qnx`: the quick-start image as shipped, everything else floats. `qnx-isolated`: our load pinned to cores 0-2 (QNX 8 has no boot-time core isolation without a custom boot image, so QNX's own services still float). `qnx-tuned`: the display driver `drm-rpi5` started on core 0 only, and the rest of the display stack (`screen`, its window manager, `io-snd`) stopped, as a headless controller would ship; preflight checks both before each window | `linux-rt`: RT kernel as installed. `linux-rt-tuned`: core 3 given to the loop with `isolcpus=managed_irq,domain,3 nohz_full=3 rcu_nocbs=3 irqaffinity=0-2` ([rt-tune.sh](scripts/linux/rt-tune.sh)); the interrupts core 3 still takes are counted per run. `linux-std`: the stock non-RT kernel, as a reference |
| Load | `fault_injector load`: 4 ordinary-priority threads streaming 32 MB each plus an SD-card writer; `mem` and `disk` run each half alone | same program, same numbers |
| Recorded per run | loop wake-up histogram (1 us buckets), missed cycles, kernel and boot line, CPU temperature, ARM clock and throttle flags at the start and end of the window | same |

Temperature, clock and throttling are read with `vcgencmd`, the firmware's own tool, present on both systems, and only outside the measured window: reading them during it raised the loop's worst wake-up from 24-29 us to 50-53 us on QNX idle (it is a firmware mailbox call). The throttle word's sticky bits still show any throttling or under-voltage that happened during the window.

### Same bootloader, same clock

The QNX and Linux tables further down were measured over three days, and the board's bootloader (in its own EEPROM, not on the card) changed in between ([configuration](docs/configuration.md)). It matters: stock QNX's worst wake-up under full load was 278 us on the 2026-05-26 bootloader, against 196-205 us on the one the board came with. So on Dec 9 we measured both kernels again, on bootloader 2026/05/26, both held at 1500 MHz by the same `arm_freq=1500`, back to back.

A kernel trace of QNX under full load first showed what was delaying its loop ([`results/wake-trace-qnx-20261208-233531.md`](results/wake-trace-qnx-20261208-233531.md), [`scripts/target/wake-trace.sh`](scripts/target/wake-trace.sh), [`tools/wake_trace.py`](tools/wake_trace.py)): the quick-start image's display driver `drm-rpi5`, whose threads run at priority 140, above the loop's 80, ran on core 3 between the loop being ready and running in 450 of 2,842 wake-ups; of the worst 28 wake-ups, 17 had `drm-rpi5`'s `card1-crtc0` thread (priority 140) on core 3 just before. `qnx-tuned` starts the driver on core 0 only and stops the rest of the display stack (checked before each `qnx-tuned` window by [preflight](scripts/target/preflight.sh)). It is not core isolation: QNX's own clock and interrupt threads still run on core 3.

| Run | Background load | Missed | p50 | p99 | p99.9 | Max | Worst / period |
|---|---|---:|---:|---:|---:|---:|---:|
| `qnx` idle | none | 0 | 4 us | 12 us | 13 us | 53 us | 2.6% |
| `qnx-tuned` idle | none | 0 | 3 us | 4 us | 6 us | 27 us | 1.4% |
| `linux-rt-tuned` idle | none | 0 | 3 us | 5 us | 5 us | 8 us | 0.4% |
| `qnx` load | memory + disk | 0 | 72 us | 151 us | 193 us | 278 us | 13.9% |
| `qnx-tuned` load | memory + disk | 0 | 66 us | 112 us | 140 us | 177 us | 8.8% |
| `linux-rt-tuned` load | memory + disk | 0 | 33 us | 43 us | 56 us | 83 us | 4.2% |

- 300 s windows; 0 missed in all six, 1500 MHz at the start and end of every window, no throttling. The Linux files record bootloader 2026/05/26 in their preflight report. The four tuned rows were run again after the loop's sample read was fixed (below, under degraded cycles); the two stock `qnx` rows ran before it. The fix comes after the wake-up is measured, so the wake-up columns still compare.
- Keeping the display stack off the loop's core cut QNX's worst wake-up under full load from 278 to 177 us, and its idle p99 from 12 to 4 us.
- At idle QNX has the lower p99 (4 against 5 us), Linux the lower worst case (8 against 27 us).
- Under full load tuned Linux is clearly ahead: median 33 against 66 us, p99 43 against 112 us, worst 83 against 177 us. That survives a fair setup.
- The bootloader barely moved Linux under load: tuned Linux's worst under full load is 83 us (76 us on the older bootloader); its idle worst rose from 6 to 8 us.
- The QNX and Linux tables below keep the earlier runs, each on one bootloader; the 8-hour soaks and the fault campaign are from those.

### Results so far: QNX 8.0

300 s windows (about 150,000 cycles each) after a 5 s settle, stack at priority 80 (loop) / 81 / 70 / 65, fixed 1500 MHz, no throttling in any run, fake servo, real RP1 GPIO. Wake-up = how late the 500 Hz loop started its cycle after the tick was due, measured by the loop itself on `CLOCK_MONOTONIC`. Worst / period = the window's worst wake-up as a share of the 2 ms cycle: the margin left before a deadline is missed.

| Run | Background load | Missed | p50 | p99 | p99.9 | Max | Worst / period |
|---|---|---:|---:|---:|---:|---:|---:|
| idle | none | 0 | 3 us | 12 us | 14 us | 43 us | 2.1% |
| disk | SD-card writer only | 0 | 4 us | 13 us | 24 us | 51 us | 2.5% |
| mem | memory threads only | 0 | 52 us | 101 us | 126 us | 202 us | 10.1% |
| load, run 1 | memory + disk | 0 | 51 us | 107 us | 141 us | 205 us | 10.2% |
| load, run 2 | memory + disk | 0 | 51 us | 107 us | 141 us | 196 us | 9.8% |
| load kept off core 3 (`qnx-isolated`) | memory + disk | 0 | 54 us | 108 us | 142 us | 209 us | 10.4% |
| llm, run 1 | a language model generating on cores 0-2 | 0 | 12 us | 73 us | 108 us | 172 us | 8.6% |
| llm, run 2 | a language model generating on cores 0-2 | 0 | 11 us | 72 us | 105 us | 161 us | 8.1% |
| llm, run 3 | a language model generating on cores 0-2 | 0 | 11 us | 70 us | 102 us | 173 us | 8.7% |

- No missed deadline in any run (about 1.35 million cycles in all). Under full load the worst wake-up uses about a tenth of the 2 ms period.
- With a real language model (Qwen2.5-0.5B on llama.cpp, ported to QNX: [docs/llm.md](docs/llm.md)) generating text on the other three cores, the loop missed nothing in three 300 s windows.
- The SD-card writer barely moves the loop; the memory threads cause almost all of the slowdown, and keeping them off the loop's core doesn't remove it.
- The real model is a gentler load than the synthetic memory threads (worst 161-173 us against 196-209 us).
- 8-hour soak under the memory load (`results/qnx-soak-20261206-223550.json`): 0 missed in 14,400,094 cycles; p99 101 us, p99.99 162 us, worst 248 us (12.4% of the period), at 1500 MHz throughout, 45.0-54.3 °C, no throttling. The worst case is higher than in any 300 s window: rarer delays only show up over hours.
- Earlier 60 s runs at the old priorities (loop at 60) are kept in `results/` and listed in [`docs/configuration.md`](docs/configuration.md); the table uses only the final configuration.

Every row comes from a file in [`results/`](results/); `python3 tools/compare.py` rebuilds the table.

### A language model on QNX 8.0: the llama.cpp port

The `llm` rows run a real model, not a synthetic load: llama.cpp built for QNX 8.0 with the SDP's own compiler, running Qwen2.5-0.5B-Instruct at 20.16 tokens per second of generation on cores 0-2. The port is small: two build options and a 34-line patch, QNX branches only (`PATH_MAX`, and thread pinning in ggml, which had no affinity code for QNX, so its pinning option silently did nothing). The same model also runs as the operator's explainer, which answers questions about the joint and has no command rights at all. What it took, the exact commit, the patch and the token rates: [docs/llm.md](docs/llm.md).

### Results so far: PREEMPT_RT Linux

Same windows, same stack, same priorities, same fake servo and real RP1 GPIO, same harness; 1500 MHz in every window by the firmware's own clock reading at its start and end, no throttling in any run. `linux-rt` is the RT kernel as installed; `linux-rt-tuned` adds core-3 isolation ([rt-tune.sh](scripts/linux/rt-tune.sh)).

| Run | Background load | Missed | p50 | p99 | p99.9 | Max | Worst / period |
|---|---|---:|---:|---:|---:|---:|---:|
| `linux-rt` idle | none | 0 | 3 us | 4 us | 6 us | 13 us | 0.7% |
| `linux-rt` disk | SD-card writer only | 0 | 3 us | 14 us | 32 us | 43 us | 2.1% |
| `linux-rt` mem | memory threads only | 0 | 51 us | 71 us | 112 us | 146 us | 7.3% |
| `linux-rt` load | memory + disk | 0 | 51 us | 84 us | 113 us | 175 us | 8.8% |
| `linux-rt-tuned` idle | none | 0 | 3 us | 5 us | 5 us | 6 us | 0.3% |
| `linux-rt-tuned` disk | SD-card writer only | 0 | 4 us | 8 us | 14 us | 23 us | 1.1% |
| `linux-rt-tuned` mem | memory threads only | 0 | 35 us | 46 us | 57 us | 82 us | 4.1% |
| `linux-rt-tuned` load | memory + disk | 0 | 34 us | 44 us | 56 us | 76 us | 3.8% |
| `linux-rt-tuned` llm, run 1 | a language model generating on cores 0-2 | 0 | 17 us | 31 us | 43 us | 67 us | 3.4% |
| `linux-rt-tuned` llm, run 2 | a language model generating on cores 0-2 | 0 | 17 us | 30 us | 40 us | 84 us | 4.2% |
| `linux-rt-tuned` llm, run 3 | a language model generating on cores 0-2 | 0 | 19 us | 31 us | 42 us | 72 us | 3.6% |

- No missed deadline in any Linux run (1,650,153 cycles in all).
- Tuned PREEMPT_RT has the lower worst case in every profile: 76 us under the full load against QNX's 196-205 us, 67-84 us with the language model against 161-173 us. Even untuned it is lower under the full load (175 us).
- The modes are not symmetric, and that favours Linux: `linux-rt-tuned` gives core 3 to the loop at boot, so nothing else is scheduled there and interrupts are moved off it (in a tuned window core 3 takes about one interrupt per cycle: 150,003 in the 150,001-cycle idle window). QNX 8 offers no boot-time isolation without a custom boot image, so on QNX the system's own services still share core 3 with the loop.
- The memory threads still cost the loop the most, as on QNX, even though on tuned Linux they never run on core 3.
- 8-hour soak under the memory load, tuned (`results/linux-rt-tuned-soak-20261207-233148.json`), the same test as the QNX soak: 0 missed in 14,400,004 cycles; p99 44 us, p99.99 64 us, worst 109 us (5.5% of the period), 1500 MHz at the start and end, 41.7-49.4 °C, no throttling. As on QNX, the worst case is higher than in any 300 s window (QNX's soak: worst 248 us).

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

## The AI on the real joint: QNX 8.0

The joint is a feedback servo on the bench ([docs/wiring.md](docs/wiring.md)): the loop drives it through the PCA9685, reads its angle from the servo's own pot through the ADS1115 and its current through the INA219. The advisor learns how much current each angle normally draws, then watches for the arm pushing against something.

[`scripts/target/detect-trials.sh`](scripts/target/detect-trials.sh) first runs the arm through holds and ramps with no hand near it, then 10 times moves it from 40 to 140 degrees while the operator holds it back by hand at about 100. [`tools/detect_trials.py`](tools/detect_trials.py) reads the advisor's log and the 1 kHz recording of the joint ([`results/detect-qnx-real-20261211-003737.log`](results/detect-qnx-real-20261211-003737.log) and the `.csv` beside it):

- No hand: 0 false alarms in 101 s.
- With a hand: in all 10 of 10 trials the advisor raised `obstruction` and sent `HOLD`, and loopd took it. Each time the loop's target became where the arm was, 63.5 to 80.5 degrees, instead of 140.
- Time to detect needs an onset that does not come from the advisor: the first moment the recording shows the arm held back, i.e. it lags its reference by more than the clean phase's worst lag (4.9 degrees) for 20 ms. The recording shows that onset in 9 trials; the advisor caught 9 of 9, 17 to 134 ms after that onset (median 94 ms).
- In trial 4 the recording shows no onset, so it is not counted. The angle reading runs high while the servo draws current, which can hide the lag: the motor and the pot share the servo's ground wire. Measuring the pot against the servo's own ground on the breadboard halved that, but the angle still reads 4.9 degrees high at 400 mA and more (median, clean phase, [`results/detect-qnx-real-20261210-230409.log`](results/detect-qnx-real-20261210-230409.log)); the rest is inside the servo's cable.
- loopd refused none of the advisor's advice in this run.

An earlier run, [`detect-qnx-real-20261211-002242.log`](results/detect-qnx-real-20261211-002242.log), is kept but not used: a second copy of the advisor, left running by its calibration script, was also sending advice to loopd (fixed in [`advisor-demo.sh`](scripts/target/advisor-demo.sh)).

## Fault campaign: QNX 8.0, fake servo

80 scripted faults (10 rounds of 8) while the loop runs armed, one at a time, each marked on the marker pin. A crash is `SIGSEGV`, a kill `SIGKILL`; a freeze is `SIGSTOP` held 500 ms and then ended with `SIGKILL` (nothing restarts a hung process by itself). Our own SLM instance restarts whatever died, including the AI advisor, which came back sandboxed every time (20 of 20 starts, from its own reports saved in the results file). [`scripts/target/fault-campaign.sh`](scripts/target/fault-campaign.sh) runs it; `python3 tools/faults.py` builds this table from [`results/faults-qnx-fake-20261206-223156.json`](results/faults-qnx-fake-20261206-223156.json) (stack at priorities 65-81). Earlier runs are kept: `faults-qnx-fake-20261206-201717.json` (the same 80 faults, before the sandbox reports were saved) and `faults-qnx-fake-20261206-190433.json` (60 faults without the advisor, old priorities).

| Fault | Injected | Loop missed deadlines | Outputs cut (trip reason) | Time to safe, ms (median / max) | Recovery, ms (median / max) | Not measured |
|---|---:|---:|---|---:|---:|---:|
| jointd crash | 10 | 0 | 0 of 10 | - | 3.7 / 4.1 | 0 |
| jointd freeze | 10 | 0 | 10 of 10 (loop requested safe) | 53.1 / 53.9 | 2.1 / 2.1 | 0 |
| i2c-dwc-rpi5 crash | 10 | 0 | 0 of 10 | - | 1.9 / 3.7 | 0 |
| i2c-dwc-rpi5 freeze | 10 | 0 | 0 of 10 | - | 2.0 / 2.0 | 0 |
| rpi_gpio crash | 10 | 0 | 0 of 10 | - | 3.3 / 3.6 | 0 |
| control_loop kill | 10 | n/a (the loop itself was killed) | 10 of 10 (heartbeat lost) | 6.7 / 7.1 | 3.1 / 3.7 | 0 |
| ai_advisor crash | 10 | 0 | 0 of 10 | - | 4.7 / 5.0 | 0 |
| ai_advisor freeze | 10 | 0 | 0 of 10 | - | 5.0 / 5.0 | 0 |

- The loop missed no deadline in any of the 70 faults it survived. Killing the loop itself is caught by the watchdog, which cut the outputs within 7.1 ms every time.
- A frozen joint driver means the loop stops getting fresh samples; it asks for safe outputs after about 53 ms, every time. A crash of the joint driver is restarted (about 3 ms) before the samples go stale, so the outputs stay on.
- I2C bus driver, BSP GPIO resource manager and AI advisor faults do not reach the loop: no deadline missed, outputs stay on. With the fake servo the joint driver does not use the I2C bus, so the I2C rows show isolation and restart, not how the joint recovers; on the real joint (below) the same faults cut the outputs.
- "Degraded" cycles (on time, but the newest sample slightly old) occur at about 3% of cycles with no fault at all (4,622 of 150,019 in `results/qnx-idle-20261206-215958.json`); across the 20 advisor faults the rate is the same (181 of 5,560 cycles, 3.3%), though a single fault saw up to 22. The same code on Linux sees far fewer: 12,238 of 14,400,004 cycles (0.08%) in the tuned 8-hour soak, against 262,554 of 14,400,094 (1.8%) in QNX's. The cause, measured by a read-only probe that reads the sample the way the loop does, beside it on core 2 ([`src/staleprobe.c`](src/staleprobe.c), [`results/staleprobe-qnx-20261209-080747.txt`](results/staleprobe-qnx-20261209-080747.txt)): on QNX the loop and the joint driver are woken by the same 1 ms clock tick, so the loop often reads the sample while the driver is writing it, and its 4 immediate retries are over before the write is. In 300 s the probe's read failed 8,402 times, every time with the writer mid-write: it finished within 4.44 us (mean 0.16 us), and in 8,401 of them the sample it then published was stamped within 5 us of the probe's wake-up. No sample was ever older than the 4 ms limit. So it is the timing of two wake-ups, not old data and not the loop's logic; the same probe on tuned Linux caught the writer mid-write 11 times in 150,000 reads (each over within 0.06 us). **Fixed on Dec 9** ([`src/ul_shm.c`](src/ul_shm.c), [`tests/test_sample_read.c`](tests/test_sample_read.c)): after its 4 immediate retries the loop keeps retrying for up to 10 us (over twice the longest write the probe saw), and judges the sample's age against the clock read after it. Degraded cycles in the same 300 s windows, before -> after: `qnx-tuned` load 5,891 -> 0; `qnx-tuned` idle 2,854 -> 0; `linux-rt-tuned` load 100 -> 0; `linux-rt-tuned` idle 14 -> 0, with 0 missed in all four. The counts above, the soaks and the fault campaign ran before the fix. Degraded cycles are on time: the loop holds its last command and only asks for safe outputs after 25 in a row (50 ms).

- Times are software timestamps on `CLOCK_MONOTONIC`, polled every 1 ms; "time to safe" is the watchdog's own trip timestamp minus the fault's. They are checked from outside the OS below.

### The same campaign on the real joint

The same 80 faults with the arm live on the servo, holding at 90 degrees (Dec 11, [`results/faults-qnx-real-20261211-003217.json`](results/faults-qnx-real-20261211-003217.json), `python3 tools/faults.py <file>`): 0 missed deadlines in the 70 faults the loop survived; the advisor came back sandboxed at all 20 of its restarts.

| Fault | Injected | Loop missed deadlines | Outputs cut (trip reason) | Time to safe, ms (median / max) | Recovery, ms (median / max) | Not measured |
|---|---:|---:|---|---:|---:|---:|
| jointd crash | 10 | 0 | 0 of 10 | - | 3.8 / 4.2 | 0 |
| jointd freeze | 10 | 0 | 10 of 10 (loop requested safe) | 52.6 / 53.9 | 4.2 / 4.3 | 0 |
| i2c-dwc-rpi5 crash | 10 | 0 | 10 of 10 (loop requested safe) | 52.4 / 53.6 | 3.5 / 3.8 | 0 |
| i2c-dwc-rpi5 freeze | 10 | 0 | 10 of 10 (loop requested safe) | 63.7 / 76.6 | 1.0 / 1.0 | 0 |
| rpi_gpio crash | 10 | 0 | 0 of 10 | - | 3.7 / 3.9 | 0 |
| control_loop kill | 10 | n/a (the loop itself was killed) | 10 of 10 (heartbeat lost) | 6.6 / 7.2 | 3.5 / 3.9 | 0 |
| ai_advisor crash | 10 | 0 | 0 of 10 | - | 7.0 / 8.3 | 0 |
| ai_advisor freeze | 10 | 0 | 0 of 10 | - | 7.2 / 9.2 | 0 |

- What the real joint changes: the I2C bus driver now carries the joint's angle and current. When it crashes or freezes, the joint driver's samples stop, and the loop holds its last command and asks for safe outputs once 25 in a row are missing (50 ms). The time to safe is that rule at work, not a missed deadline: the loop kept every one.
- The AI advisor's crash and freeze still leave the loop untouched: 0 missed, outputs never cut.

### Seen from outside the OS

The same campaign (80 faults, `results/faults-qnx-fake-20261207-190015.json`) recorded by a logic analyzer at 2 MHz (`results/e2-qnx-fake-20261207-190015.vcd.gz`, 400 s): the loop's timing pin (high while a cycle works), the fault marker (toggled at the instant of each fault) and OE (high = outputs off). [`tools/e2.py`](tools/e2.py) matches each marker edge to the Pi's own record of that fault and reads time to safe as marker edge to OE edge, on the analyzer's clock, not the Pi's.

- The outputs were cut in exactly the 20 faults where the Pi logged a trip (all 10 joint-driver freezes, all 10 loop kills) and in none of the other 60.
- Time to safe agrees with the Pi's own figure to within 2 us in every one of the 20 (joint-driver freeze 52.646 / 53.483 ms median / max on the analyzer; loop kill 6.733 / 6.938 ms).
- In the 70 faults the loop survived, the analyzer saw at most 2.04 ms between the starts of two cycles (period 2 ms): no missed deadline, seen from outside.
- The analyzer's clock runs -6.3 ppm against the Pi's; after a straight-line fit every marker edge lies within 7 us of the time the Pi recorded for that fault.
- These are times to the OE pin, the signal that switches the PCA9685's outputs off. On the real joint, below, the servo pulse itself is recorded too.

**On the real joint** (Dec 11): the campaign run again with the arm live on the servo (`results/faults-qnx-real-20261211-004905.json`), recorded with a fourth channel on the servo's own pulse, the PCA9685's channel 0 output (`results/e2-qnx-real-20261211-004905.vcd.gz`, 400 s, `python3 tools/e2.py <capture> <campaign file>`).

- 80 faults: outputs cut in exactly the 40 the Pi logged, time to safe within 3 us of the Pi's own figure; at most 2.05 ms between loop cycles in the 70 faults the loop survived
- Time to safe on the analyzer, median / max: joint-driver freeze 51.877 / 53.590 ms; I2C driver crash 53.041 / 53.482 ms; I2C driver freeze 74.498 / 75.476 ms; loop kill 6.623 / 6.972 ms.
- 0 servo pulses started while the outputs were off, in all 40 cuts: when OE goes high, the servo gets no signal.
- In the 40 faults that did not cut the outputs (joint-driver crash, GPIO manager crash, AI crash and freeze), the longest gap between two servo pulses was 19.07 ms (pulses are set to 50 Hz): the servo never lost its signal.
- The analyzer's clock runs -5.8 ppm against the Pi's; after a straight-line fit every marker edge lies within 1 us of the time the Pi recorded for that fault.

The exact configuration behind every result (kernels, clocks, priorities, the advisor's sandbox, which run used which settings) is in [`docs/configuration.md`](docs/configuration.md). The bench wiring, pin by pin with diagrams (header, breadboard, servo power, analyzer channels, I2C addresses), is in [`docs/wiring.md`](docs/wiring.md).
