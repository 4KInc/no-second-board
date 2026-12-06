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
| **Timing, seen from outside the OS** | | logic-analyzer captures of the loop's marker pin and output-enable | [pending: captures] |
| **Memory:** the AI writes to the loop's shared memory or maps the hardware registers | read-only mappings, its own uid, abilities denied and locked | sandbox probe: each forbidden action and the exact error it got | [N] of [N] refused |
| **Information:** the AI sends bad or too many commands | its only output is `HOLD` or a `BACKOFF` of at most 5 degrees, through loopd, rate-limited | [access test](scripts/target/access-test.sh) | [N] of [N] checks as specified |
| **Information:** a language model that explains the joint's state to the operator | no command rights at all: its group is accepted by no loopd node | containment test with the explainer: crash, freeze, runaway, probe | [N] missed deadlines; `HOLD` refused with [errno] |
| **Information:** the AI's requests run loopd at high priority | QNX runs loopd's thread at the client's priority | [kernel trace](scripts/pi-trace.sh) | loopd at [P] while serving the AI |
| **The loop itself fails** | a separate watchdog cuts the outputs when its heartbeat stops | fault campaign, `control_loop kill` | outputs cut within [T] ms, [N] of [N] |

## Timing is close; containment is not

We also run the same loop, on the same board, from the same source, on PREEMPT_RT Linux, tuned the way a careful integrator would (core 3 isolated, interrupts moved off it, clock pinned). Our QNX data already shows that under memory load the loop's worst wake-up is set by the Pi 5's shared memory system, not by the scheduler, so we expect a well-tuned PREEMPT_RT kernel to come close to QNX on worst-case timing: [Linux p99 / max under load, pending]. If it does, that is our result, not a problem with it.

Where the two differ is what happens when something next to the loop fails. On QNX the I2C bus driver, the GPIO manager, the joint driver and the AI are separate processes with their own memory: we kill and freeze them while the loop runs and count its deadlines. On Linux the I2C driver runs inside the kernel, so a fault there is a kernel fault and there is no process to kill. The parts of the campaign that do apply to Linux (the AI, the joint driver, the loop itself) are not built for Linux yet; until they are, the fault results are QNX only.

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
| Loop thread | `SCHED_FIFO` priority 80 (above the non-root ceiling of 63; the QNX results below were recorded at 60), pinned to core 3, memory locked | same |
| Modes | `qnx`: everything else floats. `qnx-isolated`: our load pinned to cores 0-2 (QNX 8 has no boot-time core isolation without a custom boot image, so QNX's own services still float) | `linux-rt`: RT kernel as installed. `linux-rt-tuned`: core 3 given to the loop with `isolcpus=managed_irq,domain,3 nohz_full=3 rcu_nocbs=3 irqaffinity=0-2` ([rt-tune.sh](scripts/linux/rt-tune.sh)); the interrupts core 3 still takes are counted per run. `linux-std`: the stock non-RT kernel, as a reference |
| Load | `fault_injector load`: 4 ordinary-priority threads streaming 32 MB each plus an SD-card writer; `mem` and `disk` run each half alone | same program, same numbers |
| Recorded per run | loop wake-up histogram (1 us buckets), missed cycles, kernel and boot line, CPU temperature, ARM clock and throttle flags at the start and end of the window | same |

Temperature, clock and throttling are read with `vcgencmd`, the firmware's own tool, present on both systems, and only outside the measured window: reading them during it raised the loop's worst wake-up from 24-29 us to 50-53 us on QNX idle (it is a firmware mailbox call). The throttle word's sticky bits still show any throttling or under-voltage that happened during the window.

### Results so far: QNX 8.0

60 s windows (about 30,000 cycles each) after a 5 s settle, fake servo, real RP1 GPIO. Wake-up = how late the 500 Hz loop started its cycle after the tick was due, measured by the loop itself on `CLOCK_MONOTONIC`. Worst / period = the window's worst wake-up as a share of the 2 ms cycle: the margin left before a deadline is missed.

| Run | Background load | Missed | p50 | p99 | p99.9 | Max | Worst / period |
|---|---|---:|---:|---:|---:|---:|---:|
| idle | none | 0 | 4 us | 11 us | 12 us | 25 us | 1.2% |
| disk | SD-card writer only | 0 | 4 us | 12 us | 22 us | 34 us | 1.7% |
| mem | memory threads only | 0 | 53 us | 105 us | 147 us | 261 us | 13.1% |
| load, run 1 | memory + disk | 0 | 52 us | 110 us | 191 us | 310 us | 15.5% |
| load, run 2 | memory + disk | 0 | 53 us | 110 us | 169 us | 308 us | 15.4% |
| load kept off core 3 (`qnx-isolated`) | memory + disk | 0 | 55 us | 113 us | 162 us | 259 us | 12.9% |
| llm, run 1 (300 s, priority 80) | a language model generating on cores 0-2 | 0 | 12 us | 73 us | 108 us | 172 us | 8.6% |
| llm, run 2 (300 s, priority 80) | a language model generating on cores 0-2 | 0 | 11 us | 72 us | 105 us | 161 us | 8.1% |
| llm, run 3 (300 s, priority 80) | a language model generating on cores 0-2 | 0 | 11 us | 70 us | 102 us | 173 us | 8.7% |

- No missed deadline in any run. Under full load the worst wake-up uses about a sixth of the 2 ms period.
- With a real language model (Qwen2.5-0.5B on llama.cpp, ported to QNX: [docs/llm.md](docs/llm.md)) generating text on the other three cores, the loop missed nothing in three 300 s windows.
- The SD-card writer barely moves the loop; the memory threads cause almost all of the slowdown, and keeping them off the loop's core doesn't remove it.
- These windows are short: the maximum rests on few samples. Longer runs, an overnight run, the Linux results and logic-analyzer timing captures are in progress.

Every row comes from a file in [`results/`](results/); `python3 tools/compare.py` rebuilds the table.

## Fault campaign: QNX 8.0, fake servo

80 scripted faults (10 rounds of 8) while the loop runs armed, one at a time, each marked on the marker pin. A crash is `SIGSEGV`, a kill `SIGKILL`; a freeze is `SIGSTOP` held 500 ms and then ended with `SIGKILL` (nothing restarts a hung process by itself). Our own SLM instance restarts whatever died, including the AI advisor, which comes back sandboxed every time (21 of 21 starts). [`scripts/target/fault-campaign.sh`](scripts/target/fault-campaign.sh) runs it; `python3 tools/faults.py` builds this table from [`results/faults-qnx-fake-20261206-201717.json`](results/faults-qnx-fake-20261206-201717.json) (stack at priorities 65-81). An earlier 60-fault run without the advisor, at the old priorities, is in `results/faults-qnx-fake-20261206-190433.json`.

| Fault | Injected | Loop missed deadlines | Outputs cut (trip reason) | Time to safe, ms (median / max) | Recovery, ms (median / max) | Not measured |
|---|---:|---:|---|---:|---:|---:|
| jointd crash | 10 | 0 | 0 of 10 | - | 3.3 / 3.6 | 0 |
| jointd freeze | 10 | 0 | 10 of 10 (loop requested safe) | 52.6 / 53.9 | 2.1 / 2.1 | 0 |
| i2c-dwc-rpi5 crash | 10 | 0 | 0 of 10 | - | 3.2 / 3.7 | 0 |
| i2c-dwc-rpi5 freeze | 10 | 0 | 0 of 10 | - | 2.0 / 2.0 | 0 |
| rpi_gpio crash | 10 | 0 | 0 of 10 | - | 3.2 / 3.6 | 0 |
| control_loop kill | 10 | n/a (the loop itself was killed) | 10 of 10 (heartbeat lost) | 6.6 / 7.0 | 2.0 / 3.4 | 0 |
| ai_advisor crash | 10 | 0 | 0 of 10 | - | 4.3 / 4.9 | 0 |
| ai_advisor freeze | 10 | 0 | 0 of 10 | - | 4.9 / 5.1 | 0 |

- The loop missed no deadline in any of the 70 faults it survived. Killing the loop itself is caught by the watchdog, which cut the outputs within 7.0 ms every time.
- A frozen joint driver means the loop stops getting fresh samples; it asks for safe outputs after about 53 ms, every time. A crash of the joint driver is restarted (about 3 ms) before the samples go stale, so the outputs stay on.
- I2C bus driver, BSP GPIO resource manager and AI advisor faults do not reach the loop: no deadline missed, outputs stay on. With the fake servo the joint driver does not use the I2C bus, so the I2C rows show isolation and restart, not how the joint recovers; the campaign is repeated on the real joint.
- "Degraded" cycles (on time, but the newest sample slightly old) occur at about 3% of cycles with no fault at all (924 of 30,016 in `results/containment-qnx-20261206-200901.json`, baseline-1); during advisor faults the counts (2-17 per fault) are within that background rate.
- Times are software timestamps on `CLOCK_MONOTONIC`, polled every 1 ms; "time to safe" is the watchdog's own trip timestamp minus the fault's. The logic-analyzer captures of the marker pin and OE are the external check (in progress).

The exact configuration behind every result (kernels, clocks, priorities, the advisor's sandbox, which run used which settings) is in [`docs/configuration.md`](docs/configuration.md).
