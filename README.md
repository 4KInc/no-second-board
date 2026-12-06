# Same Pi, Two Kernels

A robot joint on a Raspberry Pi 5. The same 500 Hz control loop runs on QNX 8.0 and on PREEMPT_RT Linux on the same board. On QNX we then crash and freeze the board's own drivers while the loop runs, and count its missed deadlines.

Work in progress for the QNX Global Hackathon (Robotics & Medical). Not a medical device and not certified: an architecture demonstrator.

## What this shows, and what it doesn't

*Written before the first Linux run, so the claim can't drift to fit the numbers.*

- **Worst-case timing.** Our QNX runs already show that under memory load the loop's worst wake-up is set by the Pi 5's shared memory system (caches and DRAM), not by the scheduler: keeping the load off the loop's core barely changes it (below). That is hardware, so we expect a well-tuned PREEMPT_RT kernel to land close to QNX on the memory test. If it does, we will say so.
- **Fault containment.** This is where the two kernels differ by design. On QNX the I2C bus driver, the joint driver and the loop's helpers are ordinary processes: we kill and freeze them during a run and count the loop's missed deadlines. On Linux the I2C driver runs inside the kernel, so there is no driver process to kill; a fault there is a kernel fault. We report what we can test on each, nothing more.
- **So the timing comparison supports the claim; it is not the whole claim.** The claim is that on QNX the loop keeps its deadlines while the parts around it fail.

## How the comparison is set up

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

## Results so far: QNX 8.0

60 s windows (about 30,000 cycles each) after a 5 s settle, fake servo, real RP1 GPIO. Wake-up = how late the 500 Hz loop started its cycle after the tick was due, measured by the loop itself on `CLOCK_MONOTONIC`. Worst / period = the window's worst wake-up as a share of the 2 ms cycle: the margin left before a deadline is missed.

| Run | Background load | Missed | p50 | p99 | p99.9 | Max | Worst / period |
|---|---|---:|---:|---:|---:|---:|---:|
| idle | none | 0 | 4 us | 11 us | 12 us | 25 us | 1.2% |
| disk | SD-card writer only | 0 | 4 us | 12 us | 22 us | 34 us | 1.7% |
| mem | memory threads only | 0 | 53 us | 105 us | 147 us | 261 us | 13.1% |
| load, run 1 | memory + disk | 0 | 52 us | 110 us | 191 us | 310 us | 15.5% |
| load, run 2 | memory + disk | 0 | 53 us | 110 us | 169 us | 308 us | 15.4% |
| load kept off core 3 (`qnx-isolated`) | memory + disk | 0 | 55 us | 113 us | 162 us | 259 us | 12.9% |

- No missed deadline in any run. Under full load the worst wake-up uses about a sixth of the 2 ms period.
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
