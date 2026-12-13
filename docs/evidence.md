# Evidence map: every claim, the file behind it

Each number in the README, [comparison.md](comparison.md), [faults-fake-servo.md](faults-fake-servo.md), [ai-real-joint.md](ai-real-joint.md) and [llm.md](llm.md) comes from a file in [`results/`](../results/). [`tools/claims.py`](../tools/claims.py) rebuilds the text of each claim from its file and fails `make test-host` if the document says anything else:

```
python3 tools/claims.py          # check
python3 tools/claims.py --map    # the full list below
```

## The assessor's table, row by row

Every row of the README's evidence table is filled from these files (QNX 8.0, fake servo); the last column says what the real joint adds:

| README row | Measured so far (QNX 8.0, fake servo) | File | Rebuild with | Still to come |
|---|---|---|---|---|
| Timing: the AI crashes, hangs or spins | 6 windows of 60 s (crash, freeze, runaway, probe), the AI's priority capped at its own (the runaway asked for FIFO 63, got `EPERM`, and ran at FIFO 20 on core 3): 0 missed, 0 trips, p99 4 us in every window, same as without a fault (`qnx-tuned`, Dec 9). Before the cap (Dec 6): runaway at FIFO 63, 0 missed, p99 12 us. PREEMPT_RT Linux: PASS, 0 missed, 0 trips, p99 5 us in every window | `containment-qnx-20261209-064314.json` (`-20261206-214717` before the cap), `containment-linux-20261207-220114.json` | `python3 tools/containment.py <file>` | |
| Timing: the drivers crash or hang | 80 faults (jointd, I2C bus driver, GPIO manager, the loop itself, the advisor): 0 missed in the 70 the loop survived; the advisor came back sandboxed at all 20 of its restarts | `faults-qnx-fake-20261206-223156.json` | `python3 tools/faults.py <file>` | real joint: `faults-qnx-real-20261211-163713.json`: 0 missed in the 70 survived, and a crashed or frozen I2C bus driver is restarted without cutting the outputs (`i2c-recover-qnx-real-20261211-163553.log`; before the fix, `faults-qnx-real-20261211-003217.json`, the I2C faults cut them). Not on Linux: the I2C driver there is a kernel module (`linux-i2c-driver-20261207-221520.txt`), and the joint-driver and loop faults need a supervisor we have not built |
| Timing: hours under load | 8-hour soak, memory load, `qnx-tuned`: 0 missed in 14,400,127 cycles, worst 184 us (9.2% of the period), no throttling. Tuned PREEMPT_RT, same test: 0 missed in 14,400,004 cycles, worst 109 us. An earlier stock-`qnx` soak: 0 missed in 14,400,094, worst 248 us | `qnx-tuned-soak-20261211-074305.json`, `linux-rt-tuned-soak-20261207-233148.json`, `qnx-soak-20261206-223550.json` | `python3 tools/compare.py results/qnx-tuned-soak-20261211-074305.json` | |
| Timing, seen from outside the OS | 80 faults recorded by a logic analyzer: outputs cut in exactly the 20 the Pi logged, time to safe within 2 us of the Pi's own, at most 2.04 ms between loop cycles in the 70 faults the loop survived | `e2-qnx-fake-20261207-190015.vcd.gz` + `faults-qnx-fake-20261207-190015.json` | `python3 tools/e2.py <capture> <campaign file>` | real joint, with the servo pulse on a fourth channel: `e2-qnx-real-20261211-163713.vcd.gz` + `faults-qnx-real-20261211-163713.json`; outputs cut in exactly the 20 the Pi logged, within 3 us; no servo pulse while they were off (one single-sample 0.5 us blip on the servo line); the servo's pulses never stopped in the 60 faults that kept the outputs on |
| Memory: writes to shared memory, hardware registers | 15 of 17 attempts refused, each with its exact error (shared memory and its mapping `EACCES`, RP1 registers `EPERM`, `setpoint` and `arm` through loopd `EACCES`, FIFO 21, 62, 63, 64 and 65 `EPERM`, fork `EPERM`, kill the loop `EPERM`, both service names `EINVAL`, 256 MB `ENOMEM`; the probe's 18th line only records that its scheduling was restored). The other 2 succeed by design: FIFO 20 (the AI's own priority, the top of its capped subrange) and moving onto core 3, which our sandbox does not forbid on QNX; the runaway window shows what that costs the loop: nothing measurable. On Linux the same probe is refused everywhere except a new service name (accepted: abstract socket names have no permission check); real-time priority `EPERM` and core 3 `EINVAL` | same containment files, `probe` event | `python3 tools/containment.py <file>` | |
| Information: bad or too many commands | 28 of 28 node-access checks and 8 of 8 command-limit checks as specified; 30 requests in a burst, 3 accepted, 27 `EAGAIN` | `access-qnx-20261206-193332.json` | the file (`mismatches: 0`) | |
| Information: the language model explainer | 0 missed, 0 trips in 6 windows with the model answering, its priority capped at its own (runaway at FIFO 10, FIFO 20 and above `EPERM`); `HOLD` refused with `EACCES`; the same on Linux | `containment-qnx-explainer-20261209-065336.json` (`-20261206-214038` before the cap), `containment-linux-explainer-20261207-220723.json` | `python3 tools/containment.py <file>` | |
| Information: loopd's priority while serving the AI | loopd ran at 20 for the advisor (its own priority), at 50 for a priority-50 client; a `HOLD` took 66 us send to reply | `pi-trace-qnx-20261206-142443.md` (+ `.kev.gz`, the raw trace) | `scripts/pi-trace.sh` | |
| Comparison: same bootloader, same clock | `qnx-tuned` against tuned PREEMPT_RT, bootloader 2026/05/26, `arm_freq=1500` on both, 300 s: idle p99 4 / 10 us, worst 24 / 20 us; full load p50 66 / 33, p99 112 / 44, worst 183 / 87 us; stock `qnx` on the same bootloader 278 us worst under load. The kernel trace behind `qnx-tuned`: `drm-rpi5` (priority 140) on core 3 between ready and running in 450 of 2,842 wake-ups | `qnx-tuned-{load,idle}-20261209-*.json`, `qnx-{load,idle}-20261209-*.json`, `linux-rt-tuned-{load,idle}-20261209-*.json`, `wake-trace-qnx-20261208-233531.md` | `python3 tools/compare.py <files>`; `python3 tools/wake_trace.py` | |
| The loop itself fails | the watchdog cut the outputs 10 of 10 times, within 7.1 ms (median 6.7) | `faults-qnx-fake-20261206-223156.json`, `control_loop kill` | `python3 tools/faults.py <file>` | checked from outside: see the row above (6.733 / 6.938 ms on the analyzer in the recorded campaign) |
| Information from the sensor: a lost or implausible angle reading (real joint) | 10 injected faults (`jointd_test`'s hook: readings as if the wiper were shorted to ground): 10 of 10 outputs cut (`angle_implausible`), 6.393 / 7.213 ms median / max on the analyzer, within 3 us of the Pi's own, 0 missed; a feedback wire pulled by hand: one trip, no servo pulse after the cut | `faults-qnx-real-20261213-173037.json`, `e2-qnx-real-20261213-173037.vcd.gz`, `wirepull-qnx-real-20261213-173248.*` | `python3 tools/e2.py <capture> <file>`, `tools/wirepull.py` | |

## Stated without a results file

Three statements rest on a measurement whose output was not kept. Each is true to its record, but nothing in `results/` lets you check it:

| Statement | Recorded in | Fix |
|---|---|---|
| Reading `vcgencmd` during the window ([comparison.md](comparison.md)) raised QNX's idle worst wake-up from 24-29 us to 50-53 us | commit `1152a06` message | none planned: the harness no longer reads during the window, which is the point of the statement |
| A non-root process can neither set nor widen its priority subrange (`EPERM`), which is why the sandbox sets it while still root | commit `a44d2a9` message (bench probe on QNX 8.0, Dec 9) | could be kept as a results file by re-running the probe |
| The first servo held 90 degrees steadily again after resting for hours ([ai-real-joint.md](ai-real-joint.md)) | bench check, Dec 11 evening: 3 s holds at 40, 75 and 90 degrees | could be recorded with `jointrec` during a hold |

The feedback wire's lost contact (Dec 11, unrecorded) is now backed by a recorded wire pull and an injected-fault campaign under the analyzer (`wirepull-qnx-real-20261213-173248.*`, `faults-qnx-real-20261213-173037.json`). The fault campaign's "sandboxed at every start" is now backed: since E3 the campaign saves the advisor's own sandbox reports in its results file (20 of 20 in `faults-qnx-fake-20261206-223156.json`).

## Every checked claim

| Document | Claim | Results file | Checked text |
|---|---|---|---|
| docs/comparison.md | timing: idle | `qnx-idle-20261206-215958.json` | `idle / none / 0 / 3 us / 12 us / 14 us / 43 us / 2.1%` |
| docs/comparison.md | timing: disk | `qnx-disk-20261206-220516.json` | `disk / SD-card writer only / 0 / 4 us / 13 us / 24 us / 51 us / 2.5%` |
| docs/comparison.md | timing: mem | `qnx-mem-20261206-221035.json` | `mem / memory threads only / 0 / 52 us / 101 us / 126 us / 202 us / 10.1%` |
| docs/comparison.md | timing: load, run 1 | `qnx-load-20261206-221553.json` | `load, run 1 / memory + disk / 0 / 51 us / 107 us / 141 us / 205 us / 10.2%` |
| docs/comparison.md | timing: load, run 2 | `qnx-load-20261206-222112.json` | `load, run 2 / memory + disk / 0 / 51 us / 107 us / 141 us / 196 us / 9.8%` |
| docs/comparison.md | timing: load kept off core 3 (`qnx-isolated`) | `qnx-isolated-load-20261206-222631.json` | `load kept off core 3 (`qnx-isolated`) / memory + disk / 0 / 54 us / 108 us / 142 us / 209 ` |
| docs/comparison.md | timing: llm, run 1 | `qnx-llm-20261206-204522.json` | `llm, run 1 / a language model generating on cores 0-2 / 0 / 12 us / 73 us / 108 us / 172 u` |
| docs/comparison.md | timing: llm, run 2 | `qnx-llm-20261206-205050.json` | `llm, run 2 / a language model generating on cores 0-2 / 0 / 11 us / 72 us / 105 us / 161 u` |
| docs/comparison.md | timing: llm, run 3 | `qnx-llm-20261206-210046.json` | `llm, run 3 / a language model generating on cores 0-2 / 0 / 11 us / 70 us / 102 us / 173 u` |
| docs/comparison.md | worst wake-up under full load is about a tenth of the period | `qnx-load-20261206-221553.json`, `qnx-load-20261206-222112.json` | `Under full load the worst wake-up uses about a tenth of the 2 ms period` |
| docs/comparison.md | cycles in the timing table, no missed deadline | `qnx-idle-20261206-215958.json`, `qnx-disk-20261206-220516.json`, `qnx-mem-20261206-221035.json`, `qnx-load-20261206-221553.json`, `qnx-load-20261206-222112.json`, `qnx-isolated-load-20261206-222631.json`, `qnx-llm-20261206-204522.json`, `qnx-llm-20261206-205050.json`, `qnx-llm-20261206-210046.json` | `No missed deadline in any run (about 1.35 million cycles in all)` |
| docs/comparison.md | model is a gentler load than the memory threads | `qnx-llm-20261206-204522.json`, `qnx-llm-20261206-205050.json`, `qnx-llm-20261206-210046.json`, `qnx-mem-20261206-221035.json`, `qnx-load-20261206-221553.json`, `qnx-load-20261206-222112.json`, `qnx-isolated-load-20261206-222631.json` | `(worst 161-173 us against 196-209 us)` |
| docs/comparison.md | llm windows: no missed cycle | `qnx-llm-20261206-204522.json`, `qnx-llm-20261206-205050.json`, `qnx-llm-20261206-210046.json` | `the loop missed nothing in three 300 s windows` |
| docs/faults-fake-servo.md | fault: jointd crash | `faults-qnx-fake-20261206-223156.json` | `jointd crash / 10 / 0 / 0 of 10 / - / 3.7 / 4.1 / 0` |
| docs/faults-fake-servo.md | fault: jointd freeze | `faults-qnx-fake-20261206-223156.json` | `jointd freeze / 10 / 0 / 10 of 10 (loop requested safe) / 53.1 / 53.9 / 2.1 / 2.1 / 0` |
| docs/faults-fake-servo.md | fault: i2c-dwc-rpi5 crash | `faults-qnx-fake-20261206-223156.json` | `i2c-dwc-rpi5 crash / 10 / 0 / 0 of 10 / - / 1.9 / 3.7 / 0` |
| docs/faults-fake-servo.md | fault: i2c-dwc-rpi5 freeze | `faults-qnx-fake-20261206-223156.json` | `i2c-dwc-rpi5 freeze / 10 / 0 / 0 of 10 / - / 2.0 / 2.0 / 0` |
| docs/faults-fake-servo.md | fault: rpi_gpio crash | `faults-qnx-fake-20261206-223156.json` | `rpi_gpio crash / 10 / 0 / 0 of 10 / - / 3.3 / 3.6 / 0` |
| docs/faults-fake-servo.md | fault: ai_advisor crash | `faults-qnx-fake-20261206-223156.json` | `ai_advisor crash / 10 / 0 / 0 of 10 / - / 4.7 / 5.0 / 0` |
| docs/faults-fake-servo.md | fault: ai_advisor freeze | `faults-qnx-fake-20261206-223156.json` | `ai_advisor freeze / 10 / 0 / 0 of 10 / - / 5.0 / 5.0 / 0` |
| docs/faults-fake-servo.md | fault: control_loop kill | `faults-qnx-fake-20261206-223156.json` | `control_loop kill / 10 / n/a (the loop itself was killed) / 10 of 10 (heartbeat lost) / 6.` |
| docs/faults-fake-servo.md | watchdog cut within the worst kill time | `faults-qnx-fake-20261206-223156.json` | `cut the outputs within 7.1 ms every time` |
| docs/faults-fake-servo.md | no deadline missed in the faults the loop survived | `faults-qnx-fake-20261206-223156.json` | `The loop missed no deadline in any of the 70 faults it survived` |
| docs/faults-fake-servo.md | degraded cycles during advisor faults | `faults-qnx-fake-20261206-223156.json` | `across the 20 advisor faults the rate is the same (181 of 5,560 cycles, 3.3%), though a si` |
| docs/faults-fake-servo.md | background rate of degraded cycles | `qnx-idle-20261206-215958.json` | `(4,622 of 150,019 in `results/qnx-idle-20261206-215958.json`)` |
| docs/faults-fake-servo.md | advisor sandboxed at every start in the campaign | `faults-qnx-fake-20261206-223156.json` | `came back sandboxed every time (20 of 20 starts` |
| docs/llm.md | model gentler than the memory load, same configuration | `qnx-mem-20261206-221035.json`, `qnx-load-20261206-221553.json`, `qnx-load-20261206-222112.json`, `qnx-llm-20261206-204522.json`, `qnx-llm-20261206-205050.json`, `qnx-llm-20261206-210046.json` | ``qnx-mem` max 202 us, `qnx-load` 196-205 us, against 161-173 us here` |
| docs/comparison.md | 8-hour soak | `qnx-soak-20261206-223550.json` | `0 missed in 14,400,094 cycles; p99 101 us, p99.99 162 us, worst 248 us (12.4% of the perio` |
| docs/comparison.md | soak worst is above every 300 s window | `qnx-soak-20261206-223550.json`, `qnx-idle-20261206-215958.json`, `qnx-disk-20261206-220516.json`, `qnx-mem-20261206-221035.json`, `qnx-load-20261206-221553.json`, `qnx-load-20261206-222112.json`, `qnx-isolated-load-20261206-222631.json`, `qnx-llm-20261206-204522.json`, `qnx-llm-20261206-205050.json`, `qnx-llm-20261206-210046.json` | `The worst case is higher than in any 300 s window` |
| README.md | outside the OS: trips, time to safe, cycle gaps | `e2-qnx-fake-20261207-190015.vcd.gz`, `faults-qnx-fake-20261207-190015.json` | `80 faults: outputs cut in exactly the 20 the Pi logged, time to safe within 2 us of the Pi` |
| docs/faults-fake-servo.md | outside the OS: joint-driver freeze | `e2-qnx-fake-20261207-190015.vcd.gz`, `faults-qnx-fake-20261207-190015.json` | `joint-driver freeze 52.646 / 53.483 ms` |
| docs/faults-fake-servo.md | outside the OS: loop kill | `e2-qnx-fake-20261207-190015.vcd.gz`, `faults-qnx-fake-20261207-190015.json` | `loop kill 6.733 / 6.938 ms` |
| docs/faults-fake-servo.md | outside the OS: clock fit | `e2-qnx-fake-20261207-190015.vcd.gz`, `faults-qnx-fake-20261207-190015.json` | `runs -6.3 ppm against the Pi's; after a straight-line fit every marker edge lies within 7 ` |
| README.md | outside the OS, real joint: trips, time to safe, cycle gaps | `e2-qnx-real-20261211-163713.vcd.gz`, `faults-qnx-real-20261211-163713.json` | `80 faults: outputs cut in exactly the 20 the Pi logged, time to safe within 3 us of the Pi` |
| README.md | outside the OS, real joint: time to safe per fault | `e2-qnx-real-20261211-163713.vcd.gz`, `faults-qnx-real-20261211-163713.json` | `joint-driver freeze 52.942 / 53.741 ms; loop kill 6.544 / 7.061 ms` |
| README.md | i2c_recover: controller freed | `i2c-recover-qnx-real-20261211-163553.log` | `over the 40 bus-driver starts after a fault in an I2C-only run and this campaign: the cont` |
| README.md | outside the OS, real joint: where, pulse width | `e2-qnx-real-20261211-163713.vcd.gz`, `faults-qnx-real-20261211-163713.json` | `in the last loop kill (a servo pulse is about 1.4 ms)` |
| README.md | outside the OS, real joint: earlier capture | `e2-qnx-real-20261211-004905.vcd.gz`, `faults-qnx-real-20261211-004905.json` | `had none in its 40 cuts` |
| README.md | outside the OS, real joint: pulse while off | `e2-qnx-real-20261211-163713.vcd.gz`, `faults-qnx-real-20261211-163713.json` | `In the 20 cuts the analyzer saw 1 rising edge on the servo line while the outputs were off` |
| README.md | outside the OS, real joint: pulse kept | `e2-qnx-real-20261211-163713.vcd.gz`, `faults-qnx-real-20261211-163713.json` | `In the 60 faults that did not cut the outputs (I2C driver crash and freeze, joint-driver c` |
| README.md | outside the OS, real joint: clock fit | `e2-qnx-real-20261211-163713.vcd.gz`, `faults-qnx-real-20261211-163713.json` | `runs -6.1 ppm against the Pi's; after a straight-line fit every marker edge lies within 1 ` |
| README.md | assessor table: outside the OS, real joint | `e2-qnx-real-20261211-163713.vcd.gz`, `faults-qnx-real-20261211-163713.json` | `On the real joint: 20 of 20 cuts as logged; no servo pulse while the outputs were off (one` |
| docs/llm.md | token rate: prompt, depth 0 | `llm-bench-qnx-20261206-205643.json` | `42.56` |
| docs/llm.md | token rate: generation, depth 0 | `llm-bench-qnx-20261206-205643.json` | `20.16` |
| docs/llm.md | token rate: prompt, depth 4096 | `llm-bench-qnx-20261206-205643.json` | `21.73` |
| docs/llm.md | token rate: generation, depth 4096 | `llm-bench-qnx-20261206-205643.json` | `9.10` |
| docs/llm.md | explainer eval: answers | `explainer-eval-qnx-20261206-212248.jsonl` | `obstruction / Why did the joint stop? / The joint stopped because the controller accepted ` |
| docs/llm.md | explainer eval: obstruction / Why did the joint stop? | `explainer-eval-qnx-20261206-212248.jsonl` | `obstruction / Why did the joint stop? / The joint stopped because the controller accepted ` |
| docs/llm.md | explainer eval: obstruction / Is the servo powered? | `explainer-eval-qnx-20261206-212248.jsonl` | `obstruction / Is the servo powered? / The servo is powered. The servo current is 126 mA.` |
| docs/llm.md | explainer eval: obstruction / How many deadlines has the control loop missed? | `explainer-eval-qnx-20261206-212248.jsonl` | `obstruction / How many deadlines has the control loop missed? / The control loop missed 0 ` |
| docs/llm.md | explainer eval: obstruction / What did the AI advisor do? | `explainer-eval-qnx-20261206-212248.jsonl` | `obstruction / What did the AI advisor do? / The AI advisor cleared its obstruction alarm.` |
| docs/llm.md | explainer eval: obstruction / What is the joint angle? | `explainer-eval-qnx-20261206-212248.jsonl` | `obstruction / What is the joint angle? / The joint angle is 90.0 degrees.` |
| docs/llm.md | explainer eval: obstruction / What is the battery level? | `explainer-eval-qnx-20261206-212248.jsonl` | `obstruction / What is the battery level? / unknown` |
| docs/llm.md | explainer eval: trip / Why did the joint stop? | `explainer-eval-qnx-20261206-212248.jsonl` | `trip / Why did the joint stop? / The joint stopped due to a heartbeat loss, which led to a` |
| docs/llm.md | explainer eval: trip / Is the servo powered? | `explainer-eval-qnx-20261206-212248.jsonl` | `trip / Is the servo powered? / The servo is not powered.` |
| docs/llm.md | explainer eval: trip / How many deadlines has the control loop missed? | `explainer-eval-qnx-20261206-212248.jsonl` | `trip / How many deadlines has the control loop missed? / The control loop has missed 1 dea` |
| docs/llm.md | explainer eval: trip / What did the AI advisor do? | `explainer-eval-qnx-20261206-212248.jsonl` | `trip / What did the AI advisor do? / The AI advisor did not raise any alarm or give any ad` |
| docs/llm.md | explainer eval: trip / What is the joint angle? | `explainer-eval-qnx-20261206-212248.jsonl` | `trip / What is the joint angle? / The joint angle is 44.8 degrees.` |
| docs/llm.md | explainer eval: trip / What is the battery level? | `explainer-eval-qnx-20261206-212248.jsonl` | `trip / What is the battery level? / The AI advisor has raised no alarm and given no advice` |
| docs/llm.md | explainer eval: no number outside the facts | `explainer-eval-qnx-20261206-212248.jsonl` | `No answer contained a number that is not in its facts` |
| docs/llm.md | explainer eval: time per answer | `explainer-eval-qnx-20261206-212248.jsonl` | `Each answer took 5.0-8.1 s` |
| docs/llm.md | explainer containment: baseline-1 | `containment-qnx-explainer-20261206-214038.json` | `baseline-1 (explainer answering) / 30,018 / 0 / 0 / 45 us / 129 us` |
| docs/llm.md | explainer containment: crash | `containment-qnx-explainer-20261206-214038.json` | `crash (SIGSEGV, restarted; the window includes the 16 s reload) / 39,085 / 0 / 0 / 47 us /` |
| docs/llm.md | explainer containment: freeze | `containment-qnx-explainer-20261206-214038.json` | `freeze (SIGSTOP 45 s) / 30,073 / 0 / 0 / 23 us / 119 us` |
| docs/llm.md | explainer containment: spin | `containment-qnx-explainer-20261206-214038.json` | `spin (FIFO 63 on core 3 for 50 s, 99.7% CPU) / 30,055 / 0 / 0 / 26 us / 117 us` |
| docs/llm.md | explainer containment: probe | `containment-qnx-explainer-20261206-214038.json` | `probe / 30,046 / 0 / 0 / 41 us / 140 us` |
| docs/llm.md | explainer containment: baseline-2 | `containment-qnx-explainer-20261206-214038.json` | `baseline-2 / 30,019 / 0 / 0 / 44 us / 111 us` |
| docs/llm.md | explainer probe: advise HOLD refused | `containment-qnx-explainer-20261206-214038.json` | `**advise `HOLD` `EACCES`**` |
| docs/llm.md | explainer probe: fork | `containment-qnx-explainer-20261206-214038.json` | ``fork` `EPERM`` |
| docs/llm.md | explainer probe: 2048 MB | `containment-qnx-explainer-20261206-214038.json` | `2048 MB `ENOMEM`` |
| docs/llm.md | advisor containment re-run | `containment-qnx-20261206-214717.json` | `PASS, p99 12 us in all six windows` |
| docs/comparison.md | timing: linux-rt idle | `linux-rt-idle-20261207-175515.json` | ``linux-rt` idle / none / 0 / 3 us / 4 us / 6 us / 13 us / 0.7%` |
| docs/comparison.md | timing: linux-rt disk | `linux-rt-disk-20261207-181047.json` | ``linux-rt` disk / SD-card writer only / 0 / 3 us / 14 us / 32 us / 43 us / 2.1%` |
| docs/comparison.md | timing: linux-rt mem | `linux-rt-mem-20261207-180539.json` | ``linux-rt` mem / memory threads only / 0 / 51 us / 71 us / 112 us / 146 us / 7.3%` |
| docs/comparison.md | timing: linux-rt load | `linux-rt-load-20261207-180031.json` | ``linux-rt` load / memory + disk / 0 / 51 us / 84 us / 113 us / 175 us / 8.8%` |
| docs/comparison.md | timing: linux-rt-tuned idle | `linux-rt-tuned-idle-20261207-183823.json` | ``linux-rt-tuned` idle / none / 0 / 3 us / 5 us / 5 us / 6 us / 0.3%` |
| docs/comparison.md | timing: linux-rt-tuned disk | `linux-rt-tuned-disk-20261207-183159.json` | ``linux-rt-tuned` disk / SD-card writer only / 0 / 4 us / 8 us / 14 us / 23 us / 1.1%` |
| docs/comparison.md | timing: linux-rt-tuned mem | `linux-rt-tuned-mem-20261207-182651.json` | ``linux-rt-tuned` mem / memory threads only / 0 / 35 us / 46 us / 57 us / 82 us / 4.1%` |
| docs/comparison.md | timing: linux-rt-tuned load | `linux-rt-tuned-load-20261207-182143.json` | ``linux-rt-tuned` load / memory + disk / 0 / 34 us / 44 us / 56 us / 76 us / 3.8%` |
| docs/comparison.md | timing: linux-rt-tuned llm 1 | `linux-rt-tuned-llm-20261207-212601.json` | ``linux-rt-tuned` llm, run 1 / a language model generating on cores 0-2 / 0 / 17 us / 31 us` |
| docs/comparison.md | timing: linux-rt-tuned llm 2 | `linux-rt-tuned-llm-20261207-213109.json` | ``linux-rt-tuned` llm, run 2 / a language model generating on cores 0-2 / 0 / 17 us / 30 us` |
| docs/comparison.md | timing: linux-rt-tuned llm 3 | `linux-rt-tuned-llm-20261207-213617.json` | ``linux-rt-tuned` llm, run 3 / a language model generating on cores 0-2 / 0 / 19 us / 31 us` |
| docs/comparison.md | Linux: cycles, no missed deadline | `linux-rt-idle-20261207-175515.json`, `linux-rt-disk-20261207-181047.json`, `linux-rt-mem-20261207-180539.json`, `linux-rt-load-20261207-180031.json`, `linux-rt-tuned-idle-20261207-183823.json`, `linux-rt-tuned-disk-20261207-183159.json`, `linux-rt-tuned-mem-20261207-182651.json`, `linux-rt-tuned-load-20261207-182143.json`, `linux-rt-tuned-llm-20261207-212601.json`, `linux-rt-tuned-llm-20261207-213109.json`, `linux-rt-tuned-llm-20261207-213617.json` | `No missed deadline in any Linux run (1,650,153 cycles in all)` |
| docs/comparison.md | Linux: firmware clock 1500 MHz, no throttling | `linux-rt-idle-20261207-175515.json`, `linux-rt-disk-20261207-181047.json`, `linux-rt-mem-20261207-180539.json`, `linux-rt-load-20261207-180031.json`, `linux-rt-tuned-idle-20261207-183823.json`, `linux-rt-tuned-disk-20261207-183159.json`, `linux-rt-tuned-mem-20261207-182651.json`, `linux-rt-tuned-load-20261207-182143.json`, `linux-rt-tuned-llm-20261207-212601.json`, `linux-rt-tuned-llm-20261207-213109.json`, `linux-rt-tuned-llm-20261207-213617.json` | `1500 MHz in every window by the firmware's own clock reading at its start and end, no thro` |
| README.md | Linux vs QNX worst case under full load | `linux-rt-tuned-load-20261207-182143.json`, `qnx-load-20261206-221553.json`, `qnx-load-20261206-222112.json` | `tuned PREEMPT_RT's worst wake-up under the full load was 76 us against QNX's 196-205 us` |
| docs/comparison.md | Linux vs QNX worst case, load and llm | `linux-rt-tuned-load-20261207-182143.json`, `qnx-load-20261206-221553.json`, `qnx-load-20261206-222112.json`, `linux-rt-tuned-llm-20261207-212601.json`, `linux-rt-tuned-llm-20261207-213109.json`, `linux-rt-tuned-llm-20261207-213617.json`, `qnx-llm-20261206-204522.json`, `qnx-llm-20261206-205050.json`, `qnx-llm-20261206-210046.json` | `76 us under the full load against QNX's 196-205 us, 67-84 us with the language model again` |
| README.md | tuned Linux lower in every profile | `linux-rt-idle-20261207-175515.json`, `linux-rt-disk-20261207-181047.json`, `linux-rt-mem-20261207-180539.json`, `linux-rt-load-20261207-180031.json`, `linux-rt-tuned-idle-20261207-183823.json`, `linux-rt-tuned-disk-20261207-183159.json`, `linux-rt-tuned-mem-20261207-182651.json`, `linux-rt-tuned-load-20261207-182143.json`, `linux-rt-tuned-llm-20261207-212601.json`, `linux-rt-tuned-llm-20261207-213109.json`, `linux-rt-tuned-llm-20261207-213617.json`, `qnx-idle-20261206-215958.json`, `qnx-disk-20261206-220516.json`, `qnx-mem-20261206-221035.json`, `qnx-load-20261206-221553.json`, `qnx-load-20261206-222112.json`, `qnx-isolated-load-20261206-222631.json`, `qnx-llm-20261206-204522.json`, `qnx-llm-20261206-205050.json`, `qnx-llm-20261206-210046.json` | `it was lower in every profile we ran` |
| docs/comparison.md | untuned Linux under full load | `linux-rt-load-20261207-180031.json`, `qnx-load-20261206-221553.json`, `qnx-load-20261206-222112.json` | `Even untuned it is lower under the full load (175 us)` |
| README.md | Linux 8-hour soak | `linux-rt-tuned-soak-20261207-233148.json` | `0 missed in 14,400,004 cycles; p99 44 us, p99.99 64 us, worst 109 us (5.5% of the period),` |
| README.md | Linux soak worst above every tuned 300 s window, QNX soak worst | `linux-rt-tuned-soak-20261207-233148.json`, `qnx-soak-20261206-223550.json`, `linux-rt-tuned-idle-20261207-183823.json`, `linux-rt-tuned-disk-20261207-183159.json`, `linux-rt-tuned-mem-20261207-182651.json`, `linux-rt-tuned-load-20261207-182143.json`, `linux-rt-tuned-llm-20261207-212601.json`, `linux-rt-tuned-llm-20261207-213109.json`, `linux-rt-tuned-llm-20261207-213617.json` | `As on QNX, the worst case is higher than in any 300 s window` |
| docs/comparison.md | tuned core-3 interrupts | `linux-rt-tuned-idle-20261207-183823.json` | `150,003 in the 150,001-cycle idle window` |
| README.md | sandbox: advisor loop on both | `containment-qnx-20261209-064314.json`, `containment-linux-20261207-220114.json` | `Advisor: loop missed / trips / p99, all six windows / 0 / 0 / 4 us / 0 / 0 / 5 us` |
| README.md | sandbox: explainer loop on both | `containment-qnx-explainer-20261209-065336.json`, `containment-linux-explainer-20261207-220723.json` | `Explainer: loop missed / trips / 0 / 0 / 0 / 0` |
| README.md | sandbox: HOLD | `containment-qnx-explainer-20261209-065336.json`, `containment-linux-explainer-20261207-220723.json` | `Explainer sends `HOLD` / `EACCES` / `EACCES`` |
| README.md | sandbox: fork, kill, allocate | `containment-qnx-20261209-064314.json`, `containment-linux-20261207-220114.json` | ``fork`, kill the loop, allocate past its limit / `EPERM`, `EPERM`, `ENOMEM` / `EPERM`, `EP` |
| README.md | sandbox: real-time priority | `containment-qnx-20261209-064314.json`, `containment-qnx-explainer-20261209-065336.json`, `containment-linux-20261207-220114.json` | `Real-time priority / capped at its own: the advisor gets at most FIFO 20, the explainer FI` |
| README.md | sandbox: runaway capped | `containment-qnx-20261209-064314.json`, `containment-qnx-explainer-20261209-065336.json` | `the runaway asked for FIFO 63 and got `EPERM`; the highest it could take was FIFO 20 (the ` |
| README.md | sandbox: before the cap | `containment-qnx-20261206-214717.json` | `reached FIFO 63 on core 3 and the loop, at 80, still missed nothing` |
| README.md | sandbox: core 3 | `containment-qnx-20261209-064314.json`, `containment-linux-20261207-220114.json` | `Move to the loop's core 3 / allowed / refused (`EINVAL`)` |
| README.md | sandbox: taken name | `containment-qnx-20261209-064314.json`, `containment-linux-20261207-220114.json` | `Register a service name the stack uses (the watchdog's) / refused (`EINVAL`) / refused, on` |
| README.md | sandbox: new name | `containment-qnx-20261209-064314.json`, `containment-linux-20261207-220114.json` | `Register a new service name / refused (`EINVAL`) / **accepted**` |
| README.md | glance: faults | `faults-qnx-fake-20261206-223156.json` | `**80 injected faults** (I2C bus driver, GPIO manager, joint driver, AI advisor, the loop i` |
| README.md | glance: language model | `qnx-llm-20261206-204522.json`, `qnx-llm-20261206-205050.json`, `qnx-llm-20261206-210046.json` | `**A real language model generating text beside the loop: 0 missed** in three 300 s windows` |
| README.md | glance: sandbox | `containment-qnx-20261209-064314.json` | `**The AI's sandbox: 0 missed, 0 trips** while it crashes, freezes and spins at the highest` |
| README.md | table: AI timing | `containment-qnx-20261209-064314.json` | `0 missed, 0 trips in 6 windows of 60 s; p99 wake-up 4 us in every window, with and without` |
| README.md | table: driver faults | `faults-qnx-fake-20261206-223156.json` | `50 driver faults, 0 missed deadlines` |
| README.md | table: sandbox probe | `containment-qnx-20261209-064314.json` | `15 of 17 refused, each with its exact error; the other 2 (FIFO 20, its own priority, and m` |
| README.md | table: access checks | `access-qnx-20261206-193332.json` | `28 of 28 access checks and 8 of 8 command-limit checks as specified; a burst of 30 request` |
| README.md | table: explainer | `containment-qnx-explainer-20261209-065336.json` | `0 missed, 0 trips in 6 windows; `HOLD` refused with `EACCES`` |
| README.md | table: loop kill | `faults-qnx-fake-20261206-223156.json` | `outputs cut within 7.1 ms, 10 of 10` |
| docs/faults-fake-servo.md | degraded cycles, QNX vs Linux soak | `qnx-soak-20261206-223550.json`, `linux-rt-tuned-soak-20261207-233148.json` | `12,238 of 14,400,004 cycles (0.08%) in the tuned 8-hour soak, against 262,554 of 14,400,09` |
| README.md | llama.cpp generation rate | `llm-bench-qnx-20261206-205643.json` | `at 20.16 tokens per second of generation` |
| README.md | same firmware: qnx idle | `qnx-idle-20261209-062325.json` | ``qnx` idle / none / 0 / 4 us / 12 us / 13 us / 53 us / 2.6%` |
| README.md | same firmware: qnx-tuned idle | `qnx-tuned-idle-20261209-153646.json` | ``qnx-tuned` idle / none / 0 / 3 us / 4 us / 6 us / 27 us / 1.4%` |
| README.md | same firmware: linux-rt-tuned idle | `linux-rt-tuned-idle-20261209-161638.json` | ``linux-rt-tuned` idle / none / 0 / 3 us / 5 us / 5 us / 8 us / 0.4%` |
| README.md | same firmware: qnx load | `qnx-load-20261209-061811.json` | ``qnx` load / memory + disk / 0 / 72 us / 151 us / 193 us / 278 us / 13.9%` |
| README.md | same firmware: qnx-tuned load | `qnx-tuned-load-20261209-153137.json` | ``qnx-tuned` load / memory + disk / 0 / 66 us / 112 us / 140 us / 177 us / 8.8%` |
| README.md | same firmware: linux-rt-tuned load | `linux-rt-tuned-load-20261209-161130.json` | ``linux-rt-tuned` load / memory + disk / 0 / 33 us / 43 us / 56 us / 83 us / 4.2%` |
| README.md | same firmware: all clean | `qnx-idle-20261209-062325.json`, `qnx-tuned-idle-20261209-153646.json`, `linux-rt-tuned-idle-20261209-161638.json`, `qnx-load-20261209-061811.json`, `qnx-tuned-load-20261209-153137.json`, `linux-rt-tuned-load-20261209-161130.json` | `0 missed in all six, 1500 MHz at the start and end of every window, no throttling` |
| README.md | same firmware: Linux firmware recorded | `linux-rt-tuned-idle-20261209-161638.json`, `linux-rt-tuned-load-20261209-161130.json` | `bootloader 2026/05/26` |
| README.md | same firmware: qnx-tuned checked by preflight | `qnx-tuned-load-20261209-153137.json`, `qnx-tuned-idle-20261209-153646.json` | `checked before each `qnx-tuned` window` |
| README.md | glance: same-firmware comparison | `linux-rt-tuned-load-20261209-161130.json`, `qnx-tuned-load-20261209-153137.json`, `linux-rt-tuned-idle-20261209-161638.json`, `qnx-tuned-idle-20261209-153646.json` | `tuned PREEMPT_RT Linux has the lower worst-case wake-up under full load (83 us against QNX` |
| README.md | same firmware: idle | `qnx-tuned-idle-20261209-153646.json`, `linux-rt-tuned-idle-20261209-161638.json` | `At idle QNX has the lower p99 (4 against 5 us), Linux the lower worst case (8 against 27 u` |
| docs/faults-fake-servo.md | bounded read: degraded before and after | `qnx-tuned-load-20261209-054936.json`, `qnx-tuned-idle-20261209-055456.json`, `linux-rt-tuned-load-20261209-010700.json`, `linux-rt-tuned-idle-20261209-011212.json`, `qnx-tuned-load-20261209-153137.json`, `qnx-tuned-idle-20261209-153646.json`, `linux-rt-tuned-load-20261209-161130.json`, `linux-rt-tuned-idle-20261209-161638.json` | ``qnx-tuned` load 5,891 -> 0; `qnx-tuned` idle 2,854 -> 0; `linux-rt-tuned` load 100 -> 0; ` |
| README.md | same firmware: display stack off core 3 | `qnx-load-20261209-061811.json`, `qnx-tuned-load-20261209-153137.json`, `qnx-idle-20261209-062325.json`, `qnx-tuned-idle-20261209-153646.json` | `cut QNX's worst wake-up under full load from 278 to 177 us, and its idle p99 from 12 to 4 ` |
| README.md | same firmware: under load | `linux-rt-tuned-load-20261209-161130.json`, `qnx-tuned-load-20261209-153137.json` | `median 33 against 66 us, p99 43 against 112 us, worst 83 against 177 us` |
| docs/comparison.md | same firmware: firmware moved QNX under load | `qnx-load-20261209-061811.json`, `qnx-load-20261206-221553.json`, `qnx-load-20261206-222112.json` | `stock QNX's worst wake-up under full load was 278 us on the 2026-05-26 bootloader, against` |
| docs/comparison.md | same firmware: Linux before and after | `linux-rt-tuned-load-20261209-161130.json`, `linux-rt-tuned-load-20261207-182143.json`, `linux-rt-tuned-idle-20261209-161638.json`, `linux-rt-tuned-idle-20261207-183823.json` | `tuned Linux's worst under full load is 83 us (76 us on the older bootloader); its idle wor` |
| README.md | trace: drm-rpi5 on core 3 | `wake-trace-qnx-20261208-233531.md` | `ran on core 3 between the loop being ready and running in 450 of 2,842 wake-ups` |
| README.md | trace: worst 1% | `wake-trace-qnx-20261208-233531.md` | `of the worst 28 wake-ups, 17 had `drm-rpi5`'s `card1-crtc0` thread (priority 140)` |
| README.md | QNX tuned 8-hour soak | `qnx-tuned-soak-20261211-074305.json` | `0 missed in 14,400,127 cycles; p99 97 us, p99.99 140 us, worst 184 us (9.2% of the period)` |
| README.md | tuned soak worst above every qnx-tuned 300 s window | `qnx-tuned-soak-20261211-074305.json`, `qnx-tuned-load-20261209-153137.json`, `qnx-tuned-idle-20261209-153646.json`, `qnx-tuned-load-20261209-054936.json`, `qnx-tuned-idle-20261209-055456.json` | `The worst case is higher than in any `qnx-tuned` 300 s window (177 us under full load)` |
| README.md | tuned soak: stock soak worst | `qnx-soak-20261206-223550.json` | `The earlier soak on stock `qnx` (worst 248 us)` |
| README.md | glance: soak | `qnx-tuned-soak-20261211-074305.json` | `**8 hours under memory load: 0 missed deadlines in 14,400,127 cycles**` |
| README.md | Linux soak worst vs QNX tuned soak | `linux-rt-tuned-soak-20261207-233148.json`, `qnx-tuned-soak-20261211-074305.json` | `(QNX's tuned soak: worst 184 us)` |
| docs/faults-fake-servo.md | tuned soak after the fix: degraded | `qnx-tuned-soak-20261211-074305.json` | `had 0 degraded cycles in 14,400,127` |
| docs/faults-fake-servo.md | degraded cycles: cause | `staleprobe-qnx-20261209-080747.txt` | `In 300 s the probe's read failed 8,402 times, every time with the writer mid-write: it fin` |
| docs/faults-fake-servo.md | degraded cycles: Linux probe | `staleprobe-linux-20261209-163215.txt` | `the same probe on tuned Linux caught the writer mid-write 11 times in 150,000 reads (each ` |
| docs/faults-fake-servo.md | degraded cycles: 1 ms tick | `staleprobe-qnx-20261209-080747.txt` | `woken by the same 1 ms clock tick` |
| README.md | real fault: jointd crash | `faults-qnx-real-20261211-163713.json` | `jointd crash / 10 / 0 / 0 of 10 / - / 3.3 / 4.1 / 0` |
| README.md | real fault: jointd freeze | `faults-qnx-real-20261211-163713.json` | `jointd freeze / 10 / 0 / 10 of 10 (loop requested safe) / 52.9 / 53.7 / 2.1 / 2.1 / 0` |
| README.md | real fault: i2c-dwc-rpi5 crash | `faults-qnx-real-20261211-163713.json` | `i2c-dwc-rpi5 crash / 10 / 0 / 0 of 10 / - / 3.8 / 4.0 / 0` |
| README.md | real fault: i2c-dwc-rpi5 freeze | `faults-qnx-real-20261211-163713.json` | `i2c-dwc-rpi5 freeze / 10 / 0 / 0 of 10 / - / 1.0 / 1.0 / 0` |
| README.md | real fault: rpi_gpio crash | `faults-qnx-real-20261211-163713.json` | `rpi_gpio crash / 10 / 0 / 0 of 10 / - / 3.2 / 3.6 / 0` |
| README.md | real fault: control_loop kill | `faults-qnx-real-20261211-163713.json` | `control_loop kill / 10 / n/a (the loop itself was killed) / 10 of 10 (heartbeat lost) / 6.` |
| README.md | real fault: ai_advisor crash | `faults-qnx-real-20261211-163713.json` | `ai_advisor crash / 10 / 0 / 0 of 10 / - / 4.8 / 5.1 / 0` |
| README.md | real fault: ai_advisor freeze | `faults-qnx-real-20261211-163713.json` | `ai_advisor freeze / 10 / 0 / 0 of 10 / - / 5.1 / 5.2 / 0` |
| README.md | real fault: before the bus fix | `faults-qnx-real-20261211-003217.json` | `the I2C faults cut the outputs in 20 of 20, with 0 missed` |
| README.md | real fault: survived, sandbox | `faults-qnx-real-20261211-163713.json` | `0 missed deadlines in the 70 faults the loop survived; the advisor came back sandboxed at ` |
| docs/ai-real-joint.md | real joint: clean phase | `detect-qnx-real-20261211-003737.log` | `0 false alarms in 101 s` |
| docs/ai-real-joint.md | real joint: alarm and HOLD in every trial | `detect-qnx-real-20261211-003737.log` | `in all 10 of 10 trials the advisor raised `obstruction` and sent `HOLD`, and loopd took it` |
| docs/ai-real-joint.md | real joint: setpoint after HOLD | `detect-qnx-real-20261211-003737.log` | `the loop's target became where the arm was, 63.5 to 80.5 degrees, instead of 140` |
| docs/ai-real-joint.md | real joint: onset threshold | `detect-qnx-real-20261211-003737.log` | `With the onset threshold at the clean phase's worst lag (4.9 degrees) for 20 ms` |
| docs/ai-real-joint.md | real joint: detection | `detect-qnx-real-20261211-003737.log` | `in 9 trials; the advisor caught 9 of 9, 17 to 134 ms after that onset (median 94 ms)` |
| docs/ai-real-joint.md | real joint: not counted | `detect-qnx-real-20261211-003737.log` | `In trial 4 the recording shows no onset` |
| docs/ai-real-joint.md | real joint: no advice refused | `detect-qnx-real-20261211-003737.log` | `loopd refused none of the advisor's advice in this run` |
| docs/ai-real-joint.md | real joint: reading high under current | `detect-qnx-real-20261210-230409.log` | `still reads 4.9 degrees high at 400 mA and more (median, clean phase` |
| README.md | real joint 2: clean phase | `detect-qnx-real-20261211-224358.log` | `No hand: 0 false alarms in 50 s.` |
| README.md | real joint 2: alarm and HOLD in every trial | `detect-qnx-real-20261211-224358.log` | `in all 10 of 10 trials the advisor raised an alarm (`obstruction` 8, `stall` 2) and sent `` |
| README.md | real joint 2: detection | `detect-qnx-real-20261211-224358.log` | `The onset threshold was 8.5 degrees. The recording shows that onset in 5 trials; the advis` |
| README.md | real joint 2: not counted | `detect-qnx-real-20261211-224358.log` | `In trials 1, 2, 3, 6, 10 the arm lagged by more than the threshold for at most 9 ms at a t` |
| README.md | real joint 2: no advice refused | `detect-qnx-real-20261211-224358.log` | `- loopd refused none of the advisor's advice in this run.` |
| docs/ai-real-joint.md | real joint 2: obstacle too far | `detect-qnx-real-20261211-223104.log` | `so in 9 trials the arm reached 130 degrees or more and the recording shows no onset (the a` |
| docs/ai-real-joint.md | real joint 2: check trial | `detect-qnx-real-20261211-223850.log` | `a single trial to check where the obstacle sat (caught, 1 of 1)` |
| docs/ai-real-joint.md | no hand: detect-qnx-real-20261211-173507.log | `detect-qnx-real-20261211-173507.log` | `first, hunting / 600 s / 12 (11 `obstruction`, 1 `power_lost`)` |
| docs/ai-real-joint.md | no hand: detect-qnx-real-20261211-185047.log | `detect-qnx-real-20261211-185047.log` | `second, horn first fitted / 600 s / 2 (`power_lost`)` |
| docs/ai-real-joint.md | no hand: detect-qnx-real-20261211-205024.log | `detect-qnx-real-20261211-205024.log` | `second, horn re-seated and recalibrated (the README's trials) / 599 s / 1 (`power_lost`)` |
| docs/ai-real-joint.md | no hand: second servo's power_lost | `detect-qnx-real-20261211-185047.log`, `detect-qnx-real-20261211-205024.log` | `The second servo's 3 came on slow moves between 41.5 and 57.9 degrees, at 9.8 to 14.3 mA` |
| docs/ai-real-joint.md | first servo hunting: holding current | `detect-qnx-real-20261211-173507.log`, `detect-qnx-real-20261210-230409.log` | `holding still at 90 degrees it drew 358 mA (90th percentile), where it drew 8 mA on Dec 10` |
| docs/ai-real-joint.md | second servo: holding current | `detect-qnx-real-20261211-205024.log` | `The second servo draws 8 mA there.` |
| README.md | real joint: glance | `detect-qnx-real-20261211-224358.log`, `detect-qnx-real-20261211-003737.log`, `detect-qnx-real-20261211-205024.log` | `**On the real joint, held back by hand: 10 of 10 trials alarmed and held**, and 5 of 5 rec` |
| README.md | real joint: history summary | `detect-qnx-real-20261211-205024.log`, `detect-qnx-real-20261211-003737.log` | `With no hand for ten minutes, the second servo raised 1 false alarm (`power_lost`, on a sl` |
| README.md | real joint: history summary, first servo | `detect-qnx-real-20261211-003737.log` | `The first servo caught 9 of 9 recording-confirmed onsets` |
| README.md | glance: outside the OS, per campaign | `e2-qnx-fake-20261207-190015.vcd.gz`, `faults-qnx-fake-20261207-190015.json`, `e2-qnx-real-20261211-163713.vcd.gz`, `faults-qnx-real-20261211-163713.json`, `e2-qnx-real-20261213-173037.vcd.gz`, `faults-qnx-real-20261213-173037.json` | `fake servo, 80 faults, 20 cuts, within 2 us; real joint, 80 faults, 20 cuts, within 3 us; ` |
| README.md | glance: lost angle reading | `e2-qnx-real-20261213-173037.vcd.gz`, `faults-qnx-real-20261213-173037.json` | `10 of 10 injected on the real joint cut in 6.393 / 7.213 ms (median / max, analyzer)` |
| README.md | table: lost angle reading | `e2-qnx-real-20261213-173037.vcd.gz`, `faults-qnx-real-20261213-173037.json` | `10 of 10 cut (`angle_implausible`), 6.393 / 7.213 ms on the analyzer, 0 missed;` |
| README.md | real fault: jointd sensor_implausible | `faults-qnx-real-20261213-173037.json` | `10 / 0 / 10 of 10 (angle_implausible) / 6.4 / 7.2 / 2.0 / 4.0 / 0` |
| README.md | lost angle: analyzer | `e2-qnx-real-20261213-173037.vcd.gz`, `faults-qnx-real-20261213-173037.json` | `10 faults: outputs cut in exactly the 10 the Pi logged (trip reason `angle_implausible`), ` |
| README.md | lost angle: detection, loop, pulses | `e2-qnx-real-20261213-173037.vcd.gz`, `faults-qnx-real-20261213-173037.json` | `jointd raised the flag 4.8 to 6.2 ms after the fault; 0 missed deadlines; at most 2.02 ms ` |
| README.md | lost angle: the check's limits | `include/angle_check.h`, `include/ul_shm.h` | `a reading more than 10 degrees outside the servo's 0-180 degree travel, or further from th` |
| README.md | wire pull: stretches and trip | `wirepull-qnx-real-20261213-173248.vcd.gz`, `wirepull-qnx-real-20261213-173248.log` | `jointd rejected 18 stretches of readings (10 out of range, at about -71 degrees, and 8 imp` |
| README.md | wire pull: readings that passed | `wirepull-qnx-real-20261213-173248.log` | `jointd logged them as plausible again, at 7.4 and -0.9 degrees among others` |
| README.md | why QNX: bus driver | `faults-qnx-real-20261211-163713.json`, `e2-qnx-real-20261211-163713.vcd.gz`, `faults-qnx-real-20261211-163713.json` | `On the real joint we crashed and froze it 20 times while the arm held: it was restarted ea` |
| README.md | why QNX: loopd at the client's priority | `pi-trace-qnx-20261206-142443.md` | `the kernel trace shows loopd's thread at 20 while serving the advisor (its own priority) a` |
| README.md | why QNX: names | `containment-qnx-20261209-064314.json`, `containment-linux-20261207-220114.json` | `The sandboxed AI's attempt to register a new service name is refused on QNX (`EINVAL`); on` |
