# No Second Board

**An AI and a safety-critical control loop sharing one Raspberry Pi 5, with measured freedom from interference on QNX 8.0.**

QNX Global Hackathon entry (Robotics & Medical). Not a medical device and not certified: an architecture demonstrator.

## The problem

A robot-arm maker wants to add an AI stall detector to its arm controller: a model that learns how much current each joint normally draws and notices when the arm pushes against something it shouldn't. Its safety assessor asks the obvious question: what stops the AI from disturbing the control loop that keeps the arm safe? A crash, a hang, a thread that never yields, a stray write into the loop's memory, a flood of commands.

Today the safe answer is a second board. The AI runs on its own computer, the controller is left untouched, and the assessor only has to look at the link between them. That costs a board, the link, and a second software stack to build and maintain.

This project is the evidence for leaving the second board out. The AI ([`ai_advisor`](src/ai_advisor.c)) and a 500 Hz joint control loop share one Pi 5 on QNX 8.0. We try every way we can find to make the AI, or the drivers around the loop, interfere with it, and we measure the loop: from inside, and from outside the OS with a logic analyzer on its output pins.

## The evidence, as an assessor would ask for it

The assessor is asking for freedom from interference in the ISO 26262 sense: evidence that a less trusted component (the AI) cannot cause a failure of a safety-relevant one (the loop) through timing and execution, through memory, or through the information it sends. Each row is a test we run and a file you can check.

*Numbers in brackets are placeholders until the final runs are in. What is measured so far, row by row, and the file behind every number: [docs/evidence.md](docs/evidence.md).*

| Interference the assessor worries about | How it is contained on QNX | Evidence | Result |
|---|---|---|---|
| **Timing:** the AI crashes, hangs or spins at the highest priority it can get | the loop runs at priority 80, above the non-root ceiling of 63; the AI is non-root, with a CPU budget | [containment test](scripts/target/containment-test.sh): crash, freeze, runaway, probe | [N] missed deadlines, p99 wake-up [X] us vs [Y] us without the AI |
| **Timing:** the drivers around the loop crash or hang (I2C bus, GPIO, joint driver) | each is an ordinary process, restarted by our own SLM instance | [fault campaign](scripts/target/fault-campaign.sh) | [N] faults, [N] missed deadlines |
| **Timing, seen from outside the OS** | the same fault campaign, recorded by a logic analyzer on the loop's timing pin, the fault marker and OE | [capture](scripts/e2-capture.sh), [`tools/e2.py`](tools/e2.py) | 80 faults: outputs cut in exactly the 20 the Pi logged, time to safe within 2 us of the Pi's own figure; at most 2.04 ms between loop cycles in the 70 faults the loop survived |
| **Memory:** the AI writes to the loop's shared memory or maps the hardware registers | read-only mappings, its own uid, abilities denied and locked | sandbox probe: each forbidden action and the exact error it got | [N] of [N] refused |
| **Information:** the AI sends bad or too many commands | its only output is `HOLD` or a `BACKOFF` of at most 5 degrees, through loopd, rate-limited | [access test](scripts/target/access-test.sh) | [N] of [N] checks as specified |
| **Information:** a language model that explains the joint's state to the operator | no command rights at all: its group is accepted by no loopd node | containment test with the explainer: crash, freeze, runaway, probe | [N] missed deadlines; `HOLD` refused with [errno] |
| **Information:** the AI's requests run loopd at high priority | QNX runs loopd's thread at the client's priority | [kernel trace](scripts/pi-trace.sh) | loopd at [P] while serving the AI |
| **The loop itself fails** | a separate watchdog cuts the outputs when its heartbeat stops | fault campaign, `control_loop kill` | outputs cut within [T] ms, [N] of [N] |

## Timing is close; containment is not

We also run the same loop, on the same board, from the same source, on PREEMPT_RT Linux, tuned the way a careful integrator would (core 3 isolated, interrupts moved off it, clock pinned). Our QNX data already shows that under memory load the loop's worst wake-up is set by the Pi 5's shared memory system, not by the scheduler, so we expected a well-tuned PREEMPT_RT kernel to come close to QNX on worst-case timing. It did better than close: tuned PREEMPT_RT's worst wake-up under the full load was 76 us against QNX's 196-205 us, and it was lower in every profile we ran ([results below](#results-so-far-preempt_rt-linux)). Timing is not where QNX wins on this board, and we say so.

Where the two differ is what happens when something next to the loop fails. On QNX the I2C bus driver, the GPIO manager, the joint driver and the AI are separate processes with their own memory: we kill and freeze them while the loop runs and count its deadlines. On Linux the I2C driver for the same bus is a kernel module (`i2c_designware_platform`) and its interrupt handler a kernel thread ([`results/linux-i2c-driver-20261207-221520.txt`](results/linux-i2c-driver-20261207-221520.txt)), so a fault there is a kernel fault and there is no process to kill; we do not stage one. The AI's containment does apply to both, and both pass it ([below](#the-ais-sandbox-on-both-kernels)). The joint-driver and loop-kill faults need a process supervisor on Linux, which we have not built, so the fault campaign is QNX only.

## Same Pi, Two Kernels: QNX vs PREEMPT_RT

*Written before the first Linux run, so the claim can't drift to fit the numbers.*

- **Worst-case timing.** Our QNX runs already show that under memory load the loop's worst wake-up is set by the Pi 5's shared memory system (caches and DRAM), not by the scheduler: keeping the load off the loop's core barely changes it (below). That is hardware, so we expect a well-tuned PREEMPT_RT kernel to land close to QNX on the memory test. If it does, we will say so.
- **Fault containment.** This is where the two kernels differ by design. On QNX the I2C bus driver, the joint driver and the loop's helpers are ordinary processes: we kill and freeze them during a run and count the loop's missed deadlines. On Linux the I2C driver runs inside the kernel, so there is no driver process to kill; a fault there is a kernel fault. We report what we can test on each, nothing more.
- **So the timing comparison supports the claim; it is not the whole claim.** The claim is that on QNX the loop keeps its deadlines while the parts around it fail.

### How the comparison is set up

Same board, same source tree (a thin OS layer, `include/os.h`), same loop, same load generator, same harness (`scripts/target/compare-run.sh`). Each side uses its own natural real-time primitive: a timer pulse on a private channel on QNX, `clock_nanosleep(TIMER_ABSTIME)` on Linux.

| | QNX | Linux |
|---|---|---|
| Kernel | QNX 8.0.0 (Raspberry Pi 5 quick-start image) | Raspberry Pi's kernel tree `rpi-6.18.y` (6.18.66), `bcm2712_defconfig` plus `PREEMPT_RT=y`, `NO_HZ_FULL=y`, `RCU_NOCB_CPU=y`, `HZ_1000` ([build script](scripts/linux/build-rt-kernel.sh); the exact commit and `.config` are published with the results) |
| CPU clock | fixed 1500 MHz (QNX does no frequency scaling) | pinned to the same fixed 1500 MHz for every run: `performance` governor, min = max = 1500000 kHz (stock Raspberry Pi OS would boost to 2400 MHz) |
| Loop thread | `SCHED_FIFO` priority 80 (above the non-root ceiling of 63), pinned to core 3, memory locked | same |
| Modes | `qnx`: everything else floats. `qnx-isolated`: our load pinned to cores 0-2 (QNX 8 has no boot-time core isolation without a custom boot image, so QNX's own services still float) | `linux-rt`: RT kernel as installed. `linux-rt-tuned`: core 3 given to the loop with `isolcpus=managed_irq,domain,3 nohz_full=3 rcu_nocbs=3 irqaffinity=0-2` ([rt-tune.sh](scripts/linux/rt-tune.sh)); the interrupts core 3 still takes are counted per run. `linux-std`: the stock non-RT kernel, as a reference |
| Load | `fault_injector load`: 4 ordinary-priority threads streaming 32 MB each plus an SD-card writer; `mem` and `disk` run each half alone | same program, same numbers |
| Recorded per run | loop wake-up histogram (1 us buckets), missed cycles, kernel and boot line, CPU temperature, ARM clock and throttle flags at the start and end of the window | same |

Temperature, clock and throttling are read with `vcgencmd`, the firmware's own tool, present on both systems, and only outside the measured window: reading them during it raised the loop's worst wake-up from 24-29 us to 50-53 us on QNX idle (it is a firmware mailbox call). The throttle word's sticky bits still show any throttling or under-voltage that happened during the window.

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
| Advisor: loop missed / trips / p99, all six windows | 0 / 0 / 12 us | 0 / 0 / 5 us |
| Explainer: loop missed / trips | 0 / 0 | 0 / 0 |
| Write the loop's shared memory, map the GPIO registers, send `setpoint` or `arm` through loopd | refused (`EACCES`, `EPERM`) | refused (`EACCES`) |
| Explainer sends `HOLD` | `EACCES` | `EACCES` |
| `fork`, kill the loop, allocate past its limit | `EPERM`, `EPERM`, `ENOMEM` | `EPERM`, `EPERM`, `ENOMEM` |
| Real-time priority | allowed up to FIFO 63, below the loop's 80 | refused (`EPERM`) |
| Move to the loop's core 3 | allowed | refused (`EINVAL`) |
| Register a service name the stack uses (the watchdog's) | refused (`EINVAL`) | refused, only because it is taken (`EADDRINUSE`) |
| Register a new service name | refused (`EINVAL`) | **accepted** |

- Linux's sandbox is stricter on scheduling: the AI gets no real-time priority and cannot reach core 3. On QNX the runaway reached FIFO 63 on core 3 and the loop, at 80, still missed nothing.
- QNX's is stricter on names. On QNX the right to register a name in the path space is an ability the AI does not have. Our Linux services are named abstract Unix sockets, which have no permission check, so the sandboxed AI could register any free name, including a stack service's name while that service is down. A network namespace or filesystem sockets would close that on Linux; our sandbox does not use them.

Files: [`containment-qnx-20261206-214717.json`](results/containment-qnx-20261206-214717.json), [`containment-qnx-explainer-20261206-214038.json`](results/containment-qnx-explainer-20261206-214038.json), [`containment-linux-20261207-220114.json`](results/containment-linux-20261207-220114.json), [`containment-linux-explainer-20261207-220723.json`](results/containment-linux-explainer-20261207-220723.json); `python3 tools/containment.py <file>` prints each one's table, sandbox and every probe result.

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
- I2C bus driver, BSP GPIO resource manager and AI advisor faults do not reach the loop: no deadline missed, outputs stay on. With the fake servo the joint driver does not use the I2C bus, so the I2C rows show isolation and restart, not how the joint recovers; the campaign is repeated on the real joint.
- "Degraded" cycles (on time, but the newest sample slightly old) occur at about 3% of cycles with no fault at all (4,622 of 150,019 in `results/qnx-idle-20261206-215958.json`); across the 20 advisor faults the rate is the same (181 of 5,560 cycles, 3.3%), though a single fault saw up to 22.
- Times are software timestamps on `CLOCK_MONOTONIC`, polled every 1 ms; "time to safe" is the watchdog's own trip timestamp minus the fault's. They are checked from outside the OS below.

### Seen from outside the OS

The same campaign (80 faults, `results/faults-qnx-fake-20261207-190015.json`) recorded by a logic analyzer at 2 MHz (`results/e2-qnx-fake-20261207-190015.vcd.gz`, 400 s): the loop's timing pin (high while a cycle works), the fault marker (toggled at the instant of each fault) and OE (high = outputs off). [`tools/e2.py`](tools/e2.py) matches each marker edge to the Pi's own record of that fault and reads time to safe as marker edge to OE edge, on the analyzer's clock, not the Pi's.

- The outputs were cut in exactly the 20 faults where the Pi logged a trip (all 10 joint-driver freezes, all 10 loop kills) and in none of the other 60.
- Time to safe agrees with the Pi's own figure to within 2 us in every one of the 20 (joint-driver freeze 52.646 / 53.483 ms median / max on the analyzer; loop kill 6.733 / 6.938 ms).
- In the 70 faults the loop survived, the analyzer saw at most 2.04 ms between the starts of two cycles (period 2 ms): no missed deadline, seen from outside.
- The analyzer's clock runs -6.3 ppm against the Pi's; after a straight-line fit every marker edge lies within 7 us of the time the Pi recorded for that fault.
- These are times to the OE pin, the signal that switches the PCA9685's outputs off; the PCA9685 is not wired yet, so the servo pulse itself is checked with the real joint.

The exact configuration behind every result (kernels, clocks, priorities, the advisor's sandbox, which run used which settings) is in [`docs/configuration.md`](docs/configuration.md).
