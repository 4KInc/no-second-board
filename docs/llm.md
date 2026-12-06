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

| Run | Cycles | Missed | Trips | p50 | p99 | p99.9 | Max | Max / 2 ms period | Temperature |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| [`qnx-llm-20261206-204522.json`](../results/qnx-llm-20261206-204522.json) | 150,076 | 0 | 0 | 12 us | 73 us | 108 us | 172 us | 8.6% | 54 -> 66 C, no throttling |
| [`qnx-llm-20261206-205050.json`](../results/qnx-llm-20261206-205050.json) | 151,590 | 0 | 0 | 11 us | 72 us | 105 us | 161 us | 8.1% | 56 -> 67 C, no throttling |
| [`qnx-llm-20261206-210046.json`](../results/qnx-llm-20261206-210046.json) | 150,075 | 0 | 0 | 11 us | 70 us | 102 us | 173 us | 8.7% | 54 -> 68 C, no throttling |

- 0 missed deadlines and 0 trips in all three. The worst wake-up (161-173 us) used under 9% of the 2 ms period.
- The model is a gentler load on the loop than the synthetic memory load (`qnx-mem`: max 261 us, `qnx-load`: 308-310 us, both 60 s windows at the old priorities, so not a like-for-like comparison).
- The first two runs' preflight reports were not stored in the file (a `compare-run.sh` bug, fixed before the third run); preflight did run and pass, because `compare-run.sh` writes no results file otherwise. The third run stores it: loop `SCHED_FIFO` 80, runmask core 3.
- Not yet run: the same profile on tuned PREEMPT_RT, and a soak.

