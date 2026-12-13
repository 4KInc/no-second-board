# Fault campaign on the fake servo

The first fault campaign and logic-analyzer capture, before the real joint was wired. The real joint's campaign is in the [README](../README.md#fault-campaign-on-the-real-joint-qnx-80).

## The campaign

80 scripted faults (10 rounds of 8) while the loop runs armed, one at a time, each marked on the marker pin. A crash is `SIGSEGV`, a kill `SIGKILL`; a freeze is `SIGSTOP` held 500 ms and then ended with `SIGKILL` (nothing restarts a hung process by itself). Our own SLM instance restarts whatever died, including the AI advisor, which came back sandboxed every time (20 of 20 starts, from its own reports saved in the results file). [`scripts/target/fault-campaign.sh`](../scripts/target/fault-campaign.sh) runs it; `python3 tools/faults.py` builds this table from [`results/faults-qnx-fake-20261206-223156.json`](../results/faults-qnx-fake-20261206-223156.json) (stack at priorities 65-81). Earlier runs are kept: `faults-qnx-fake-20261206-201717.json` (the same 80 faults, before the sandbox reports were saved) and `faults-qnx-fake-20261206-190433.json` (60 faults without the advisor, old priorities).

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
- "Degraded" cycles (on time, but the newest sample slightly old) occur at about 3% of cycles with no fault at all (4,622 of 150,019 in `results/qnx-idle-20261206-215958.json`); across the 20 advisor faults the rate is the same (181 of 5,560 cycles, 3.3%), though a single fault saw up to 22. The same code on Linux sees far fewer: 12,238 of 14,400,004 cycles (0.08%) in the tuned 8-hour soak, against 262,554 of 14,400,094 (1.8%) in QNX's. The cause, measured by a read-only probe that reads the sample the way the loop does, beside it on core 2 ([`src/staleprobe.c`](../src/staleprobe.c), [`results/staleprobe-qnx-20261209-080747.txt`](../results/staleprobe-qnx-20261209-080747.txt)): on QNX the loop and the joint driver are woken by the same 1 ms clock tick, so the loop often reads the sample while the driver is writing it, and its 4 immediate retries are over before the write is. In 300 s the probe's read failed 8,402 times, every time with the writer mid-write: it finished within 4.44 us (mean 0.16 us), and in 8,401 of them the sample it then published was stamped within 5 us of the probe's wake-up. No sample was ever older than the 4 ms limit. So it is the timing of two wake-ups, not old data and not the loop's logic; the same probe on tuned Linux caught the writer mid-write 11 times in 150,000 reads (each over within 0.06 us). **Fixed on Dec 9** ([`src/ul_shm.c`](../src/ul_shm.c), [`tests/test_sample_read.c`](../tests/test_sample_read.c)): after its 4 immediate retries the loop keeps retrying for up to 10 us (over twice the longest write the probe saw), and judges the sample's age against the clock read after it. Degraded cycles in the same 300 s windows, before -> after: `qnx-tuned` load 5,891 -> 0; `qnx-tuned` idle 2,854 -> 0; `linux-rt-tuned` load 100 -> 0; `linux-rt-tuned` idle 14 -> 0, with 0 missed in all four. The counts above, the soaks and the fault campaign ran before the fix. The `qnx-tuned` 8-hour soak run after it (`results/qnx-tuned-soak-20261211-074305.json`) had 0 degraded cycles in 14,400,127. Degraded cycles are on time: the loop holds its last command and only asks for safe outputs after 25 in a row (50 ms).

- Times are software timestamps on `CLOCK_MONOTONIC`, polled every 1 ms; "time to safe" is the watchdog's own trip timestamp minus the fault's. They are checked from outside the OS below.

## Seen from outside the OS

The same campaign (80 faults, `results/faults-qnx-fake-20261207-190015.json`) recorded by a logic analyzer at 2 MHz (`results/e2-qnx-fake-20261207-190015.vcd.gz`, 400 s): the loop's timing pin (high while a cycle works), the fault marker (toggled at the instant of each fault) and OE (high = outputs off). [`tools/e2.py`](../tools/e2.py) matches each marker edge to the Pi's own record of that fault and reads time to safe as marker edge to OE edge, on the analyzer's clock, not the Pi's.

<p align="center"><img src="media/trace-fake-jointd-freeze.svg" alt=""><br><sub>One joint-driver freeze from this campaign, drawn from the capture: the loop keeps every cycle, then the outputs are cut. The fake servo has no servo line, so the capture has three channels.</sub></p>

- The outputs were cut in exactly the 20 faults where the Pi logged a trip (all 10 joint-driver freezes, all 10 loop kills) and in none of the other 60.
- Time to safe agrees with the Pi's own figure to within 2 us in every one of the 20 (joint-driver freeze 52.646 / 53.483 ms median / max on the analyzer; loop kill 6.733 / 6.938 ms).
- In the 70 faults the loop survived, the analyzer saw at most 2.04 ms between the starts of two cycles (period 2 ms): no missed deadline, seen from outside.
- The analyzer's clock runs -6.3 ppm against the Pi's; after a straight-line fit every marker edge lies within 7 us of the time the Pi recorded for that fault.
- These are times to the OE pin, the signal that switches the PCA9685's outputs off. On the real joint the servo pulse itself is recorded too ([README](../README.md#seen-from-outside-the-os)).
