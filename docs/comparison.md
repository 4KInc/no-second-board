# Same Pi, Two Kernels: the full comparison

The setup and the first QNX and Linux tables, each measured on one bootloader. The summary, the same-bootloader table and the 8-hour soaks are in the [README](../README.md#same-pi-two-kernels-qnx-vs-preempt_rt). Every row comes from a file in [`results/`](../results/); [`tools/claims.py`](../tools/claims.py) checks the numbers here as it does the README's.

<p align="center"><img src="media/card-swap.gif" alt="" width="420"><br><sub>The QNX card out, the Linux card in: every row on this page ran on this one board.</sub></p>

## How the comparison is set up

Same board, same source tree (a thin OS layer, `include/os.h`), same loop, same load generator, same harness (`scripts/target/compare-run.sh`). Each side uses its own natural real-time primitive: a timer pulse on a private channel on QNX, `clock_nanosleep(TIMER_ABSTIME)` on Linux.

| | QNX | Linux |
|---|---|---|
| Kernel | QNX 8.0.0 (Raspberry Pi 5 quick-start image) | Raspberry Pi's kernel tree `rpi-6.18.y` (6.18.66), `bcm2712_defconfig` plus `PREEMPT_RT=y`, `NO_HZ_FULL=y`, `RCU_NOCB_CPU=y`, `HZ_1000` ([build script](../scripts/linux/build-rt-kernel.sh); the exact commit and `.config` are published with the results) |
| CPU clock | 1500 MHz. QNX does no frequency scaling; on the 2026-05-26 bootloader the firmware otherwise starts it at 2400 MHz, so `config.txt` sets `arm_freq=1500` | 1500 MHz for every run: `performance` governor, min = max = 1500000 kHz (stock Raspberry Pi OS would boost to 2400 MHz); on the 2026-05-26 bootloader that alone left the firmware at 2400 MHz, so `config.txt` also sets `arm_freq=1500`, as on QNX |
| Loop thread | `SCHED_FIFO` priority 80 (above the non-root ceiling of 63), pinned to core 3, memory locked | same |
| Modes | `qnx`: the quick-start image as shipped, everything else floats. `qnx-isolated`: our load pinned to cores 0-2 (QNX 8 has no boot-time core isolation without a custom boot image, so QNX's own services still float). `qnx-tuned`: the display driver `drm-rpi5` started on core 0 only, and the rest of the display stack (`screen`, its window manager, `io-snd`) stopped, as a headless controller would ship; preflight checks both before each window | `linux-rt`: RT kernel as installed. `linux-rt-tuned`: core 3 given to the loop with `isolcpus=managed_irq,domain,3 nohz_full=3 rcu_nocbs=3 irqaffinity=0-2` ([rt-tune.sh](../scripts/linux/rt-tune.sh)); the interrupts core 3 still takes are counted per run. `linux-std`: the stock non-RT kernel, as a reference |
| Load | `fault_injector load`: 4 ordinary-priority threads streaming 32 MB each plus an SD-card writer; `mem` and `disk` run each half alone | same program, same numbers |
| Recorded per run | loop wake-up histogram (1 us buckets), missed cycles, kernel and boot line, CPU temperature, ARM clock and throttle flags at the start and end of the window | same |

Temperature, clock and throttling are read with `vcgencmd`, the firmware's own tool, present on both systems, and only outside the measured window: reading them during it raised the loop's worst wake-up from 24-29 us to 50-53 us on QNX idle (it is a firmware mailbox call). The throttle word's sticky bits still show any throttling or under-voltage that happened during the window.

## Results so far: QNX 8.0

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
- With a real language model (Qwen2.5-0.5B on llama.cpp, ported to QNX: [docs/llm.md](llm.md)) generating text on the other three cores, the loop missed nothing in three 300 s windows.
- The SD-card writer barely moves the loop; the memory threads cause almost all of the slowdown, and keeping them off the loop's core doesn't remove it.
- The real model is a gentler load than the synthetic memory threads (worst 161-173 us against 196-209 us).
- 8-hour soak under the memory load (`results/qnx-soak-20261206-223550.json`): 0 missed in 14,400,094 cycles; p99 101 us, p99.99 162 us, worst 248 us (12.4% of the period), at 1500 MHz throughout, 45.0-54.3 °C, no throttling. The worst case is higher than in any 300 s window: rarer delays only show up over hours.
- Earlier 60 s runs at the old priorities (loop at 60) are kept in `results/` and listed in [`docs/configuration.md`](configuration.md); the table uses only the final configuration.

Every row comes from a file in [`results/`](../results/); `python3 tools/compare.py` rebuilds the table.

## Results so far: PREEMPT_RT Linux

Same windows, same stack, same priorities, same fake servo and real RP1 GPIO, same harness; 1500 MHz in every window by the firmware's own clock reading at its start and end, no throttling in any run. `linux-rt` is the RT kernel as installed; `linux-rt-tuned` adds core-3 isolation ([rt-tune.sh](../scripts/linux/rt-tune.sh)).

<p align="center"><img src="media/linux-run.gif" alt="" width="720"><br><sub>Tuned PREEMPT_RT Linux under full load, live on the same Pi (sped up, simulated joint). This is the Dec 12 run from the demo video, not one of the windows in the table below. <a href="../results/linux-rt-tuned-load-20261212-142210.json">run</a></sub></p>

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

## Bootloader history

The earlier QNX and Linux tables (on this page) were measured over three days, and the board's bootloader (in its own EEPROM, not on the card) changed in between ([configuration](configuration.md)). It matters: stock QNX's worst wake-up under full load was 278 us on the 2026-05-26 bootloader, against 196-205 us on the one the board came with. So on Dec 9 we measured both kernels again, on bootloader 2026/05/26, both held at 1500 MHz by the same `arm_freq=1500`, back to back.

- The bootloader barely moved Linux under load: tuned Linux's worst under full load is 83 us (76 us on the older bootloader); its idle worst rose from 6 to 8 us.
- The earlier QNX and Linux tables on this page keep the earlier runs, each on one bootloader; the Linux 8-hour soak, the first QNX soak and the fake-servo fault campaign are from those.
