# Evidence map: every claim, the file behind it

Each number in the README and in [llm.md](llm.md) comes from a file in [`results/`](../results/). [`tools/claims.py`](../tools/claims.py) rebuilds the text of each claim from its file and fails `make test-host` if the document says anything else:

```
python3 tools/claims.py          # check
python3 tools/claims.py --map    # the full list below
```

## The assessor's table, row by row

The README's evidence table still has placeholders for the final runs (QNX at the final priorities, PREEMPT_RT, the real joint). What is measured so far, and where:

| README row | Measured so far (QNX 8.0, fake servo) | File | Rebuild with | Still to come |
|---|---|---|---|---|
| Timing: the AI crashes, hangs or spins | 6 windows of 60 s (crash, freeze, runaway at FIFO 63 on core 3, probe): 0 missed, 0 trips, p99 12 us in every window, same as without a fault | `containment-qnx-20261206-214717.json` | `python3 tools/containment.py <file>` | Linux run |
| Timing: the drivers crash or hang | 80 faults (jointd, I2C bus driver, GPIO manager, the loop itself, the advisor): 0 missed in the 70 the loop survived | `faults-qnx-fake-20261206-201717.json` | `python3 tools/faults.py <file>` | real joint; Linux (the parts that apply) |
| Timing, seen from outside the OS | not yet | | | logic-analyzer captures (E2) |
| Memory: writes to shared memory, hardware registers | 13 of 16 attempts refused, each with its exact error (shared memory and its mapping `EACCES`, RP1 registers `EPERM`, FIFO above 63 `EPERM`, fork `EPERM`, kill the loop `EPERM`, service names `EINVAL`, 256 MB `ENOMEM`). The other 3 succeed by design: FIFO 62 and 63 (the non-root ceiling, below the stack) and moving onto core 3, which QNX's abilities cannot forbid; the runaway window shows what that costs the loop: nothing measurable | same containment file, `probe` event | `python3 tools/containment.py <file>` | Linux run |
| Information: bad or too many commands | 28 of 28 node-access checks and 8 of 8 command-limit checks as specified; 30 requests in a burst, 3 accepted, 27 `EAGAIN` | `access-qnx-20261206-193332.json` | the file (`mismatches: 0`) | |
| Information: the language model explainer | 0 missed, 0 trips in 6 windows with the model answering; `HOLD` refused with `EACCES` | `containment-qnx-explainer-20261206-214038.json` | `python3 tools/containment.py <file>` | Linux run |
| Information: loopd's priority while serving the AI | loopd ran at 20 for the advisor (its own priority), at 50 for a priority-50 client; a `HOLD` took 66 us send to reply | `pi-trace-qnx-20261206-142443.md` (+ `.kev.gz`, the raw trace) | `scripts/pi-trace.sh` | |
| The loop itself fails | the watchdog cut the outputs 10 of 10 times, within 7.0 ms (median 6.6) | `faults-qnx-fake-20261206-201717.json`, `control_loop kill` | `python3 tools/faults.py <file>` | logic-analyzer check of OE |

## Stated without a results file

Two statements rest on a measurement whose output was not kept. They are true to the record in the commit messages, but nothing in `results/` lets you check them:

| Statement | Recorded in | Fix |
|---|---|---|
| Reading `vcgencmd` during the window raised QNX's idle worst wake-up from 24-29 us to 50-53 us | commit `1152a06` message | none planned: the harness no longer reads during the window, which is the point of the statement |
| The advisor came back sandboxed every time in the fault campaign (21 of 21 starts) | commit `4c69f6c` message, counted from the advisor's log on the Pi, since overwritten | `fault-campaign.sh` now saves the advisor's sandbox reports in its results file and `tools/faults.py` counts them; the next campaign run backs it |

## Every checked claim

| Document | Claim | Results file | Checked text |
|---|---|---|---|
| README.md | timing: idle | `qnx-idle-20261206-174042.json` | `idle / none / 0 / 4 us / 11 us / 12 us / 25 us / 1.2%` |
| README.md | timing: disk | `qnx-disk-20261206-180852.json` | `disk / SD-card writer only / 0 / 4 us / 12 us / 22 us / 34 us / 1.7%` |
| README.md | timing: mem | `qnx-mem-20261206-180745.json` | `mem / memory threads only / 0 / 53 us / 105 us / 147 us / 261 us / 13.1%` |
| README.md | timing: load, run 1 | `qnx-load-20261206-174149.json` | `load, run 1 / memory + disk / 0 / 52 us / 110 us / 191 us / 310 us / 15.5%` |
| README.md | timing: load, run 2 | `qnx-load-20261206-175403.json` | `load, run 2 / memory + disk / 0 / 53 us / 110 us / 169 us / 308 us / 15.4%` |
| README.md | timing: load kept off core 3 (`qnx-isolated`) | `qnx-isolated-load-20261206-175511.json` | `load kept off core 3 (`qnx-isolated`) / memory + disk / 0 / 55 us / 113 us / 162 us / 259 ` |
| README.md | timing: llm, run 1 (300 s, priority 80) | `qnx-llm-20261206-204522.json` | `llm, run 1 (300 s, priority 80) / a language model generating on cores 0-2 / 0 / 12 us / 7` |
| README.md | timing: llm, run 2 (300 s, priority 80) | `qnx-llm-20261206-205050.json` | `llm, run 2 (300 s, priority 80) / a language model generating on cores 0-2 / 0 / 11 us / 7` |
| README.md | timing: llm, run 3 (300 s, priority 80) | `qnx-llm-20261206-210046.json` | `llm, run 3 (300 s, priority 80) / a language model generating on cores 0-2 / 0 / 11 us / 7` |
| README.md | worst wake-up under full load is about a sixth of the period | `qnx-load-20261206-174149.json`, `qnx-load-20261206-175403.json` | `Under full load the worst wake-up uses about a sixth of the 2 ms period` |
| README.md | llm windows: no missed cycle | `qnx-llm-20261206-204522.json`, `qnx-llm-20261206-205050.json`, `qnx-llm-20261206-210046.json` | `the loop missed nothing in three 300 s windows` |
| README.md | fault: jointd crash | `faults-qnx-fake-20261206-201717.json` | `jointd crash / 10 / 0 / 0 of 10 / - / 3.3 / 3.6 / 0` |
| README.md | fault: jointd freeze | `faults-qnx-fake-20261206-201717.json` | `jointd freeze / 10 / 0 / 10 of 10 (loop requested safe) / 52.6 / 53.9 / 2.1 / 2.1 / 0` |
| README.md | fault: i2c-dwc-rpi5 crash | `faults-qnx-fake-20261206-201717.json` | `i2c-dwc-rpi5 crash / 10 / 0 / 0 of 10 / - / 3.2 / 3.7 / 0` |
| README.md | fault: i2c-dwc-rpi5 freeze | `faults-qnx-fake-20261206-201717.json` | `i2c-dwc-rpi5 freeze / 10 / 0 / 0 of 10 / - / 2.0 / 2.0 / 0` |
| README.md | fault: rpi_gpio crash | `faults-qnx-fake-20261206-201717.json` | `rpi_gpio crash / 10 / 0 / 0 of 10 / - / 3.2 / 3.6 / 0` |
| README.md | fault: ai_advisor crash | `faults-qnx-fake-20261206-201717.json` | `ai_advisor crash / 10 / 0 / 0 of 10 / - / 4.3 / 4.9 / 0` |
| README.md | fault: ai_advisor freeze | `faults-qnx-fake-20261206-201717.json` | `ai_advisor freeze / 10 / 0 / 0 of 10 / - / 4.9 / 5.1 / 0` |
| README.md | fault: control_loop kill | `faults-qnx-fake-20261206-201717.json` | `control_loop kill / 10 / n/a (the loop itself was killed) / 10 of 10 (heartbeat lost) / 6.` |
| README.md | watchdog cut within the worst kill time | `faults-qnx-fake-20261206-201717.json` | `cut the outputs within 7.0 ms every time` |
| README.md | no deadline missed in the faults the loop survived | `faults-qnx-fake-20261206-201717.json` | `The loop missed no deadline in any of the 70 faults it survived` |
| README.md | degraded cycles during advisor faults | `faults-qnx-fake-20261206-201717.json` | `the counts (2-17 per fault)` |
| README.md | background rate of degraded cycles | `containment-qnx-20261206-200901.json` | `924 of 30,016 in `results/containment-qnx-20261206-200901.json`` |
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
