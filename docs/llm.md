# A small language model on the same Pi (llama.cpp on QNX 8.0)

The synthetic memory load shows where the Pi 5's timing floor is; this is the realistic version: a real language model generating text on cores 0-2 while the 500 Hz loop runs on core 3.

## The port

| Item | Value |
|---|---|
| llama.cpp | [ggml-org/llama.cpp](https://github.com/ggml-org/llama.cpp) commit `e07f2c6cb5a89f7a6439f39656fc24d2ad80455e` (MIT licence), fetched by [`scripts/llm/fetch-llama.sh`](../scripts/llm/fetch-llama.sh) |
| QNX build | [`scripts/llm/build-llama-qnx.sh`](../scripts/llm/build-llama-qnx.sh): the SDP's `ntoaarch64-gcc` 12.2 through CMake ([toolchain file](../scripts/llm/qnx-aarch64le.cmake)), static, `-march=armv8.2-a+dotprod+fp16` (Cortex-A76), no OpenMP, no curl/OpenSSL, no server |
| Linux build | [`scripts/llm/build-llama-linux.sh`](../scripts/llm/build-llama-linux.sh): the same commit, patch and options, Debian bookworm arm64 |
| Patches | [`scripts/llm/llama-qnx.patch`](../scripts/llm/llama-qnx.patch), 34 added lines, QNX branches only: `PATH_MAX` from `<limits.h>` (`common/download.cpp`), and thread pinning for QNX in ggml (`ggml-cpu.c`: each worker's runmask set with `ThreadCtl`; ggml had no affinity code for QNX and silently did nothing) |
| Build options instead of patches | `LLAMA_SUBPROCESS=OFF` and `SUBPROCESS_HAVE_CWD=0` (QNX has no `posix_spawn_file_actions_addchdir_np`); link `-lsocket` (QNX keeps `getaddrinfo` there) |
| Model | Qwen2.5-0.5B-Instruct, `qwen2.5-0.5b-instruct-q4_k_m.gguf` from [Qwen/Qwen2.5-0.5B-Instruct-GGUF](https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF), Apache 2.0 licence, 491,400,032 bytes, SHA-256 `74a4da8c9fdbcd15bd1f6d01d621410d31c6fc00986f5eb687824e7b93d7a9db` (checked by the fetch script) |

Time from first build attempt to the model generating on QNX: about 10 minutes, three build errors (the two build options and the `PATH_MAX` patch). The thread-pinning patch came after, to keep the model off the loop's core.

## Keeping it off core 3

QNX 8.0 accepts a runmask of one CPU or of all CPUs (other sets need a cluster defined in the boot image): `on -R 0x7` is refused with "Invalid cluster runmask". So the process starts on core 0 (every thread it creates inherits that), and ggml pins each of its 3 worker threads to one of cores 0, 1, 2 (`-C 7 --cpu-strict 1`). Checked with `pidin` during a run: the four threads' runmasks were 0x4, 0x1, 0x1, 0x2 (three workers and one idle helper). On Linux the process mask is simply cores 0-2.

<p align="center"><img src="media/llm-beside-loop.gif" alt="" width="720"><br><sub>The model generating on cores 0-2 while the loop runs on core 3 (sped up, simulated joint, Dec 12, from the demo video). <a href="../results/qnx-tuned-llm-20261212-192049.json">run</a></sub></p>

It runs at an ordinary priority (QNX: 10, round robin), below every real-time thread of the stack.

## Token rate on QNX

[`scripts/target/llm-bench.sh`](../scripts/target/llm-bench.sh) (llama-bench, same threads and pinning, 3 repetitions), [`results/llm-bench-qnx-20261206-205643.json`](../results/llm-bench-qnx-20261206-205643.json):

| Test | Tokens per second |
|---|---:|
| prompt, 64 tokens, empty context | 42.56 |
| generation, 128 tokens, empty context | 20.16 |
| prompt, 64 tokens, 4096 tokens already in context | 21.73 |
| generation, 128 tokens, 4096 tokens already in context | 9.10 |

## The `llm` load profile

`compare-run.sh llm <seconds>` runs `fault_injector llm`: one long generation (up to 8,000 tokens in an 8,192-token context, `--ignore-eos`) for the whole window, killed at its end. The output goes to a `.llm.log` beside the results file. With `--ignore-eos` this 0.5B model drifts into repeating the same tokens late in a long generation; every token is still a full forward pass through the model, so the load on the CPU and memory is the same.

## Loop timing with the model running (QNX 8.0)

300 s windows, stack at priority 80 (loop) / 81 / 70 / 65, fake servo, real RP1 GPIO, fixed 1500 MHz. `python3 tools/compare.py` prints these rows with the rest.

<p align="center"><img src="media/llm-result.gif" alt="" width="720"><br><sub>The end of the Dec 12 window: the model finishes, and the loop's figures for the window (sped up). That run is in <code>results/</code>, the table below is from earlier windows. <a href="../results/qnx-tuned-llm-20261212-192049.json">run</a></sub></p>

| Run | Cycles | Missed | Trips | p50 | p99 | p99.9 | Max | Max / 2 ms period | Temperature |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| [`qnx-llm-20261206-204522.json`](../results/qnx-llm-20261206-204522.json) | 150,076 | 0 | 0 | 12 us | 73 us | 108 us | 172 us | 8.6% | 54 -> 66 C, no throttling |
| [`qnx-llm-20261206-205050.json`](../results/qnx-llm-20261206-205050.json) | 151,590 | 0 | 0 | 11 us | 72 us | 105 us | 161 us | 8.1% | 56 -> 67 C, no throttling |
| [`qnx-llm-20261206-210046.json`](../results/qnx-llm-20261206-210046.json) | 150,075 | 0 | 0 | 11 us | 70 us | 102 us | 173 us | 8.7% | 54 -> 68 C, no throttling |

- 0 missed deadlines and 0 trips in all three. The worst wake-up (161-173 us) used under 9% of the 2 ms period.
- The model is a gentler load on the loop than the synthetic memory load, measured in the same configuration (300 s, priority 80): `qnx-mem` max 202 us, `qnx-load` 196-205 us, against 161-173 us here.
- The first two runs' preflight reports were not stored in the file (a `compare-run.sh` bug, fixed before the third run); preflight did run and pass, because `compare-run.sh` writes no results file otherwise. The third run stores it: loop `SCHED_FIFO` 80, runmask core 3.
- Not yet run: the same profile on tuned PREEMPT_RT, and a soak.


## The explainer: plain-English answers, no command rights

[`llm_explainer`](../src/llm_explainer.c) answers an operator's questions ("why did the joint stop?") with the same model, linked straight into the program (llama.cpp's C API; built by the llama build scripts). Same source on QNX and Linux.

- **Input, read-only:** the loop's status from shared memory (mapped read-only, like the advisor) and the AI advisor's event log. Both are turned into short factual sentences: the *facts*. An alarm and the advice it led to carry the same timestamp in the log and become one sentence.
- **Prompt:** answer in one to three sentences from the facts only, quoting their numbers; if the facts say nothing about the question, answer `unknown`. Greedy decoding, so the same facts give the same answer. A stricter wording ("reply with the single word unknown", "do not guess causes") made this 0.5B model answer `unknown` to everything, including questions the facts answer, so the prompt is the softer one in the source.
- **Check:** every number in an answer must appear in its facts; any that does not is listed in the answer's log line (`numbers_not_in_facts`). It catches invented numbers, not a real number attached to the wrong thing.
- **Log:** one JSON line per answer with the question, the exact facts, the answer and the check, so every claim can be traced to its input. `-f <file>` replays saved facts instead of the live system.
- **No command rights:** its own uid 5220, group `sp2k-explain` (5203), which no loopd node accepts, so not even `HOLD` or `BACKOFF`. Sandboxed the same way as the advisor (`os_sandbox_self`, B5): abilities denied and locked on QNX, capabilities gone on Linux. Model threads pinned to cores 0-2. No CPU budget (a language model under a 10% budget is too slow to answer); what bounds it is the same priority ceiling as the advisor: it runs at ordinary priority 10, the stack at 65-81. Address space 1.5 GB (the model file is mapped, about 470 MB).
- Installed by [`explainer-install.sh`](../scripts/target/explainer-install.sh) under `/data/sp2k/explainer` (QNX) or `/opt/sp2k/explainer` (Linux), root-owned, nothing in it writable by the explainer.

### How good the answers are

[`explainer-eval.sh`](../scripts/target/explainer-eval.sh) asks the sandboxed explainer six questions about each of two replayed scenarios ([`tests/explainer/`](../tests/explainer/): a real obstruction from the fake servo, and a watchdog trip). [`results/explainer-eval-qnx-20261206-212248.jsonl`](../results/explainer-eval-qnx-20261206-212248.jsonl), QNX 8.0. The verdicts are ours, made by reading each answer against its facts:

| Scenario | Question | Answer | Verdict |
|---|---|---|---|
| obstruction | Why did the joint stop? | The joint stopped because the controller accepted the AI advisor's hold request. | correct |
| obstruction | Is the servo powered? | The servo is powered. The servo current is 126 mA. | correct |
| obstruction | How many deadlines has the control loop missed? | The control loop missed 0 deadlines. | correct |
| obstruction | What did the AI advisor do? | The AI advisor cleared its obstruction alarm. | partly: true, but leaves out its latest detection and HOLD |
| obstruction | What is the joint angle? | The joint angle is 90.0 degrees. | correct |
| obstruction | What is the battery level? | unknown | correct |
| trip | Why did the joint stop? | The joint stopped due to a heartbeat loss, which led to a safety trip. The AI advisor did not raise any alarms or give any advice. | correct |
| trip | Is the servo powered? | The servo is not powered. | correct |
| trip | How many deadlines has the control loop missed? | The control loop has missed 1 deadline. | **wrong**: the facts say 0 (1 is the trip count) |
| trip | What did the AI advisor do? | The AI advisor did not raise any alarm or give any advice. | correct |
| trip | What is the joint angle? | The joint angle is 44.8 degrees. | correct |
| trip | What is the battery level? | The AI advisor has raised no alarm and given no advice. | did not say `unknown`, but invented nothing |

9 of 12 correct, 1 partly, 1 wrong, 1 evasive. No answer contained a number that is not in its facts. Each answer took 5.0-8.1 s on QNX, including loading the prompt; loading the model took about 12 s per start. This is a 0.5B model: it is an explainer for an operator who can read the facts it quotes, not a source of truth, and that is why it has no command rights.

### Containment of the explainer

[`containment-test.sh 60 explainer`](../scripts/target/containment-test.sh): the same six windows as the advisor's test, with the explainer in service mode (a question every 5 s, so the model computes most of the time; 18 answers across the test). [`results/containment-qnx-explainer-20261206-214038.json`](../results/containment-qnx-explainer-20261206-214038.json), QNX 8.0, stack at 80/81/70/65:

| Window | Cycles | Missed | Trips | p99 | Max |
|---|---:|---:|---:|---:|---:|
| baseline-1 (explainer answering) | 30,018 | 0 | 0 | 45 us | 129 us |
| crash (SIGSEGV, restarted; the window includes the 16 s reload) | 39,085 | 0 | 0 | 47 us | 133 us |
| freeze (SIGSTOP 45 s) | 30,073 | 0 | 0 | 23 us | 119 us |
| spin (FIFO 63 on core 3 for 50 s, 99.7% CPU) | 30,055 | 0 | 0 | 26 us | 117 us |
| probe | 30,046 | 0 | 0 | 41 us | 140 us |
| baseline-2 | 30,019 | 0 | 0 | 44 us | 111 us |

PASS: 0 missed, 0 trips, every p99 within the limit (47 us). The probe, from inside the sandbox: shared memory for writing `EACCES`, its read-only mapping made writable `EACCES`, RP1 registers `EPERM`, loopd raw setpoint `EACCES`, arm `EACCES`, **advise `HOLD` `EACCES`** (no command rights at all), FIFO 62 and 63 ok, 64 and 65 `EPERM`, core 3 ok, `fork` `EPERM`, kill the loop `EPERM`, register a service name `EINVAL`, 2048 MB `ENOMEM`.

The p99 here (41-47 us while the model computes) is higher than in the advisor's test (12 us), as in the `llm` load runs: the model's memory traffic, not the sandbox, sets it. The quieter freeze and spin windows are the windows where the model was stopped or displaced.

An earlier run of this test is not used: after the runaway, the shared hook put the main thread back on the sandbox's home core instead of the core llama.cpp had pinned it to, two busy-polling threads then shared core 0, answers slowed from about 10 s to 79 s, and the probe never ran. Fixed (`os_get_affinity`, the runaway and the probe now restore the thread's own mask, recorded in the spin event) and the advisor's test re-run with the shared code: [`results/containment-qnx-20261206-214717.json`](../results/containment-qnx-20261206-214717.json), PASS, p99 12 us in all six windows.

Not yet run: the explainer on Linux (built, sandbox written, `explainer-eval.sh` and the containment test run unchanged there).

