# Configuration of every result

Everything a No Second Board result depends on, for both kernels. Timing runs made with the current harness ([`compare-run.sh`](../scripts/target/compare-run.sh), from commit `46a70d0`) also record their own kernel version, boot command line (identifiers redacted), CPU clock, temperature, throttle flags and preflight report in the results file, so a run can be checked against this page. The QNX timing files committed so far were recorded before that harness: they hold the kernel version but not the clock, temperature, throttle word or preflight (see [Which configuration each result used](#which-configuration-each-result-used)).

## Hardware

One Raspberry Pi 5, 8 GB (4 x Cortex-A76), powered by the CanaKit supply. The same board runs both kernels; only the microSD card is swapped.

The board's bootloader (in its own EEPROM, not on the card) differs between the results. The QNX results from Dec 6-7 ran on the bootloader the board came with; its version was not recorded. Raspberry Pi OS updated it to `2026/12/02` on the Linux card's first boot, and every Linux result ran on that version. The QNX image (built 2026-06-05) then no longer booted, so the bootloader was set back to Raspberry Pi's `2026/05/26` release (`pieeprom-2026-05-26.bin`) and the Linux card's automatic updater was masked; QNX results from Dec 8 on run on `2026/05/26`.

## QNX

| Item | Setting |
|---|---|
| OS | QNX 8.0.0, Raspberry Pi 5 quick-start image (`uname -v`: 2026/06/05-16:21:14EDT) |
| CPU clock | fixed 1500 MHz: QNX does no frequency scaling. On the 2026-05-26 bootloader the firmware starts QNX at 2400 MHz unless `config.txt` says otherwise, so from Dec 9 `/boot/config.txt` ends with `arm_freq=1500`. Read with `vcgencmd measure_clock arm` before and after every window |
| Core isolation | none at boot (QNX 8 would need a custom boot image). `qnx-isolated` runs pin our background load to cores 0-2 with runmasks; QNX's own services still run on any core |
| `qnx-tuned` (Dec 9) | `/system/etc/startup/post_startup.sh` starts the display driver as `on -C 0 drm-rpi5 -u 36:36` (core 0 only; it has threads at priority 140 and also provides `/dev/vcio` for `vcgencmd`, so it keeps running), and `screen`, `fullscreen-winmgr` and `io-snd` are stopped after boot. `preflight.sh` fails a `qnx-tuned` window if any of the three runs or the driver's runmask is not `0x00000001` |
| Process manager | `procnto-smp-instr` as shipped in the image, started without `-P`, so the non-root priority ceiling is the default 63. No adaptive partitioning (APS) scheduler in this image |
| I2C bus driver | `i2c-dwc-rpi5` for bus 1, run and restarted by our own SLM instance ([`sp2k-slm.xml`](../scripts/target/sp2k-slm.xml), started by [`slm-start.sh`](../scripts/target/slm-start.sh)) |
| Our SLM instance | at `/dev/sp2k/slm`: `i2c1` (bus 1 driver), `rpi_gpio` (`-u 522:522`), `watchdog`, `loopd`, `jointd`, `ai_advisor` (`-Z`), `control_loop`; every component is restarted when it dies |

## Linux

| Item | Setting |
|---|---|
| Distribution | Raspberry Pi OS (64-bit, Debian 13 trixie) on a separate card; its stock kernel `6.18.65+rpt-rpi-2712` stays installed beside the RT one |
| RT kernel | Raspberry Pi's kernel tree, branch `rpi-6.18.y`, commit `c9052a63bb0e133439573d6eb78cfa98c36f19bf`, release `6.18.66-v8-16k-rt+`, built by [`scripts/linux/build-rt-kernel.sh`](../scripts/linux/build-rt-kernel.sh) |
| Kernel config | `bcm2712_defconfig` (Raspberry Pi's own Pi 5 config) with these changes and no others: |
| | `CONFIG_PREEMPT_RT=y` (with `CONFIG_EXPERT=y`, its prerequisite) |
| | `CONFIG_NO_HZ_FULL=y` (stock: `CONFIG_NO_HZ_IDLE=y`) |
| | `CONFIG_RCU_NOCB_CPU=y` |
| | `CONFIG_HZ_1000=y` (stock: `CONFIG_HZ_250=y`) |
| | `CONFIG_LOCALVERSION="-v8-16k-rt"` |
| | The build checks each in the final `.config` and stops if one did not stick. The full `.config` is published with the Linux results. |
| Install | beside the stock kernel in `/boot/firmware/rt/`, selected with `os_prefix=rt/`; tested once with `tryboot` before being made the default ([`install-rt-kernel.sh`](../scripts/linux/install-rt-kernel.sh)) |
| CPU clock | every Linux run is pinned to a fixed 1500 MHz, the clock QNX runs at: `performance` governor, `scaling_min_freq` = `scaling_max_freq` = 1500000 kHz. `compare-run.sh` refuses to run if the clock reads otherwise, records it with `vcgencmd` before and after the window, and restores the previous settings afterwards |
| `linux-rt` | the RT kernel with the boot line as installed |
| `linux-rt-tuned` | the same kernel, booted with `isolcpus=managed_irq,domain,3 nohz_full=3 rcu_nocbs=3 irqaffinity=0-2` ([`rt-tune.sh on`](../scripts/linux/rt-tune.sh)). The preflight also moves any interrupt still allowed on core 3 to cores 0-2 and checks each move; interrupts whose affinity cannot be changed are listed in the results file. The interrupts core 3 handles during each window are counted |
| `linux-std` | the stock (non-RT) Raspberry Pi OS kernel, for reference (supported by the harness, not run) |

## The stack (identical on both kernels)

| Process | Core | Scheduling | Memory |
|---|---|---|---|
| `control_loop` (500 Hz) | 3 | `SCHED_FIFO` 80 | locked (`mlockall`) |
| `watchdog` | 2 | `SCHED_FIFO` 81 | locked |
| `jointd` | 1 | `SCHED_FIFO` 70 | |
| `loopd` | 0 | `SCHED_FIFO` 65 | |
| `ai_advisor` | QNX: 0; Linux: 0-2 | sandboxed, see below | |
| background load (`fault_injector load`) | not pinned (`qnx-isolated`: cores 0-2) | ordinary priority | |

The stack runs above priority 63 on purpose ([`include/ul_rt.h`](../include/ul_rt.h)): on this QNX image a non-root process may use any priority up to 63 (measured from inside the advisor's sandbox: `SCHED_FIFO` 62 and 63 accepted, 64 and 65 refused with `EPERM`), so only priorities above 63 are out of every non-root process's reach. The QNX timing results committed before this change (`results/qnx-*-20261206-17*.json`, `-18*.json`) were recorded with the loop at 60, watchdog 61, jointd 30, loopd 25; the final runs use the priorities above.

Each side uses its own natural timing primitive: a timer pulse on a private channel on QNX, `clock_nanosleep(TIMER_ABSTIME)` on Linux (see [`include/os.h`](../include/os.h)).

## The harness

[`scripts/target/compare-run.sh`](../scripts/target/compare-run.sh), the same script on both kernels:

1. starts the stack fresh and arms it, then waits 5 s;
2. runs [`preflight.sh`](../scripts/target/preflight.sh): the loop's scheduling policy, priority, core and locked memory as the kernel reports them, and in tuned Linux mode every isolation setting. Any failure stops the run, so a misconfigured run never produces a results file. The report is copied into the results file;
3. reads temperature, ARM clock and the firmware throttle word with `vcgencmd` (the firmware's own tool, present on both kernels);
4. measures the window (idle, or with a background load) between two counter snapshots;
5. reads temperature, clock and throttle word again and writes `results/<label>-<time>.json`.

Temperature and throttling are read only outside the window: reading them during it raised the loop's worst wake-up on QNX idle from 24-29 us to 50-53 us (a firmware mailbox call). The throttle word's sticky bits (16-19, "has occurred since boot") still show any under-voltage, clock capping or throttling that happened during the window, and a run where one was newly set is marked invalid. QNX's `vcgencmd get_throttled` returns the same firmware word as on Linux; we have not seen a bit set on either kernel, because the board has not throttled.

Loads: `load` = 4 ordinary-priority threads each streaming over 32 MB plus a writer putting 1 MB blocks on the SD card; `mem` and `disk` = each half alone; `soak` = hours of the memory-only load (the half that causes almost all of the slowdown; the SD writer wrote 1,388 MB in a 60 s window, `results/qnx-disk-20261206-180852.json`, which at that rate is about 660 GB over 8 hours), or `soak <hours> full` for both halves.

## Who may command the joint

loopd is the only way in, with one access table for both kernels ([`include/loopd_core.h`](../include/loopd_core.h)). On QNX the resource manager library checks it when a node is opened; on Linux loopd checks it against the socket peer's uid, gid and supplementary groups.

| Node | Mode, owner:group | Who |
|---|---|---|
| `status` | 0444 root:root | anyone reads |
| `setpoint` | 0664 root:sp2k-op | anyone reads; root and the operator group write any setpoint |
| `arm` | 0200 root:root | root only |
| `advise` | 0660 root:sp2k-advise | root and the advisor group: `HOLD`, or `BACKOFF <deg>` within 5 deg of the HOLD point, at most 3 at once and 10 per second |

Groups: `sp2k-op` (gid 5201) and `sp2k-advise` (gid 5202), created by [`advise-groups.sh`](../scripts/target/advise-groups.sh); the advisor runs as uid 5210. [`access-test.sh`](../scripts/target/access-test.sh) tries every operation as root, an operator, the advisor and an unrelated user and records the exact error each gets (`results/access-*.json`).

## The AI advisor's sandbox

`ai_advisor -Z` calls `os_sandbox_self()` ([`include/os.h`](../include/os.h)) as root before it does anything else; each kernel uses its own mechanisms. Only the protections that differ between the kernels, and how each is enforced, are listed; "measured" means from [`containment-test.sh`](../scripts/target/containment-test.sh)'s probe, run inside the sandbox.

<p align="center"><img src="media/priority-eperm.gif" alt="" width="720"><br><sub>The sandbox at work: the advisor asks for priority 63 and QNX refuses with <code>EPERM</code>, its cap is its own priority, 20 (sped up, from the containment test in the demo video). <a href="../results/containment-qnx-20261212-174919.json">run</a></sub></p>

| Protection | QNX 8.0 (measured: `results/containment-qnx-20261206-200901.json`) | Linux (measured: `results/containment-linux-20261207-220114.json`) |
|---|---|---|
| CPU budget | `SCHED_SPORADIC`: priority 20 for 2 ms per 20 ms, then 5. **Not a boundary against a hostile advisor**: it may change its own policy (measured: it switched itself to `SCHED_FIFO` 63). What holds is the priority cap below | cgroup v2 `cpu.max` 2 ms per 20 ms on its own cgroup, which it cannot leave without privileges; `SCHED_OTHER` nice 10 |
| Real-time priority | from Dec 9: `PROCMGR_AID_PRIORITY` allowed only in the subrange 1 to the AI's own priority (advisor 20, explainer 10) for non-root, denied for root, both locked, set before the AI drops to its uid. A non-root process can neither set nor widen the subrange (`EPERM`, bench probe). Before Dec 9: the non-root ceiling 63 (procnto default). The stack runs at 65-81 either way | unprivileged processes get no real-time priority (`RLIMIT_RTPRIO` 0, no capabilities) |
| Cores | runmask on core 0, but the advisor can move itself (measured: onto the loop's core 3; the loop at 80 preempts it) | cgroup `cpuset.cpus` 0-2, which it cannot widen |
| Physical memory, registers | `PROCMGR_AID_MEM_PHYS` (and `IO`, `INTERRUPT`, ...) denied and locked: RP1 mapping `EPERM` | no capabilities; `/dev/mem` root-only, `/dev/gpiomem0` group `gpio` |
| New processes | `PROCMGR_AID_FORK` / `SPAWN` denied: `fork` `EPERM` | seccomp filter: `clone` only with `CLONE_THREAD`, `fork`/`vfork` `EPERM`, threads allowed (`RLIMIT_NPROC` 0 would also block threads: on Linux they count against it) |
| Service names | `PROCMGR_AID_PATHSPACE` denied: `name_attach` refused (`EINVAL`), so it cannot register a name or impersonate a service | abstract Unix socket names have no access control: it can bind any free `sp2k/...` name (only a name already held is refused) |

The same on both, by file permissions and uid: the shared memory is root-owned 0644 (opening it for writing `EACCES`; making its own read-only mapping writable `EACCES`), loopd's raw setpoint and arm nodes refuse it (`EACCES`), it cannot signal the stack (`kill` `EPERM`), and `RLIMIT_AS` 64 MB stops a large allocation (`ENOMEM`).


## Priority inheritance through loopd (QNX)

loopd runs at priority 65, but on QNX a server thread runs at the priority of the client whose message it is handling. The kernel trace in [`results/pi-trace-qnx-20261206-142443.md`](../results/pi-trace-qnx-20261206-142443.md) (raw `.kev.gz` beside it; [`scripts/pi-trace.sh`](../scripts/pi-trace.sh) captures and decodes it) shows loopd's thread at **20** while serving the sandboxed advisor's HOLD (the advisor is `SCHED_SPORADIC` 20) and at **50** while serving a root client at 50. So the advisor cannot get work done in loopd above its own priority: its requests queue behind everything the stack does at 65-81. Each call is three messages (open, read or write, close); the advisor's HOLD write took 66 us from send to reply.

## The AI advisor's settings

| Item | Setting |
|---|---|
| Install | QNX `/data/sp2k/advisor`, Linux `/opt/sp2k/advisor`: `bin/` root-owned 0755, `state/` owned by the advisor 0700 ([`advisor-install.sh`](../scripts/target/advisor-install.sh)) |
| Identity | uid 5210, group `sp2k-advise` (5202), no other groups |
| Sandbox (`-Z`) | cores: QNX core 0, Linux cores 0-2; CPU budget 2 ms per 20 ms (QNX: sporadic priority 20, then 5); address space 64 MB |
| Sampling | 100 Hz reads of the shared memory, judged in windows of about 100 ms |
| Model | statistical backend, frozen after calibration (`adapt: frozen`); calibration from a sweep ([`advisor-calibrate.sh`](../scripts/target/advisor-calibrate.sh)) saved to `state/cal.txt` |
| Output | `HOLD` and `BACKOFF` through `/dev/loop/advise` only |

The explainer (`llm_explainer -Z`, [llm.md](llm.md)): uid 5220, group `sp2k-explain` (5203, which no loopd node accepts), process on core 0 (QNX) or cores 0-2 (Linux) with its 3 model threads pinned to cores 0-2, no CPU budget (QNX `SCHED_RR` 10; Linux nice 10, cgroup `sp2k-explainer` with `cpu.max` "max"), address space 1.5 GB, the same abilities denied and locked as the advisor.

## Which configuration each result used

Pi 5, fixed 1500 MHz, fake servo with the real RP1 GPIO output pins, except the files named `-real-`: those ran on the real joint ([wiring.md](wiring.md), wired Dec 9), with `jointd` reading the PCA9685, ADS1115 and INA219 (`slm-start.sh --real`, the same stack without `jointd -f`, using `ul/joint.cal` from `jointcal`). QNX results on QNX 8.0.0 (`2026/06/05-16:21:14EDT`); Linux results on `6.18.66-v8-16k-rt+` (`#2 SMP PREEMPT_RT Sun Dec  6 18:41:14 UTC 2026`), each file records its kernel and boot line.

| Result | What | Stack priorities (loop / watchdog / jointd / loopd) | Window | Recorded clock, temperature, preflight |
|---|---|---|---|---|
| `qnx-idle-20261206-174042.json` | timing, no load | 60 / 61 / 30 / 25 | 60 s | no (before the current harness) |
| `qnx-load-20261206-174149.json`, `qnx-load-20261206-175403.json` | timing, memory + disk load | 60 / 61 / 30 / 25 | 60 s | no |
| `qnx-isolated-load-20261206-175511.json` | timing, load pinned to cores 0-2 | 60 / 61 / 30 / 25 | 60 s | no |
| `qnx-mem-20261206-180745.json`, `qnx-disk-20261206-180852.json` | timing, each half of the load | 60 / 61 / 30 / 25 | 60 s | no |
| `faults-qnx-fake-20261206-190433.json` | fault campaign, 60 faults, no advisor | 60 / 61 / 30 / 25 | per fault | not applicable |
| `access-qnx-20261206-193332.json` | loopd access table, every role | not relevant to the result | | not applicable |
| `advisor-demo-qnx-20261206-195614.log` | advisor end to end on fake faults | 60 / 61 / 30 / 25 | | not applicable |
| `containment-qnx-20261206-200901.json` | advisor containment, six windows | 80 / 81 / 70 / 65 | 60 s each | wake-up statistics per window; no clock or temperature |
| `faults-qnx-fake-20261206-201717.json` | fault campaign, 80 faults with the advisor under SLM | 80 / 81 / 70 / 65 | per fault | not applicable |
| `qnx-idle-20261206-215958.json`, `qnx-disk-20261206-220516.json`, `qnx-mem-20261206-221035.json`, `qnx-load-20261206-221553.json`, `qnx-load-20261206-222112.json`, `qnx-isolated-load-20261206-222631.json` | final timing runs (the README table) | 80 / 81 / 70 / 65 | 300 s | clock, temperature, throttle and preflight: yes |
| `qnx-soak-20261206-223550.json` | 8-hour soak, memory load only | 80 / 81 / 70 / 65 | 28,800 s | clock, temperature, throttle and preflight: yes |
| `faults-qnx-fake-20261206-223156.json` | fault campaign, 80 faults (the README table), with the advisor's sandbox reports | 80 / 81 / 70 / 65 | per fault | not applicable |
| `faults-qnx-fake-20261207-190015.json` + `e2-qnx-fake-20261207-190015.vcd.gz` | fault campaign, 80 faults, recorded by the logic analyzer (D0 timing pin, D1 marker, D2 OE, 2 MHz, 400 s) | 80 / 81 / 70 / 65 | per fault | not applicable; stack started by hand after a power cycle |
| `pi-trace-qnx-20261206-142443.md` (+ `.kev.gz`) | kernel trace, priority inheritance through loopd | 80 / 81 / 70 / 65 | 3 s | not applicable (file name in the Mac's local time) |
| `qnx-llm-20261206-204522.json`, `-205050.json`, `-210046.json` (+ `.llm.log`) | timing with the language model generating on cores 0-2 ([llm.md](llm.md)) | 80 / 81 / 70 / 65 | 300 s | clock, temperature, throttle: yes; preflight stored only in `-210046` (passed in all three) |
| `llm-bench-qnx-20261206-205643.json` | the model's token rate | not relevant | | not applicable |
| `explainer-eval-qnx-20261206-212248.jsonl` | the explainer's answers on replayed facts | not relevant | | not applicable |
| `containment-qnx-explainer-20261206-214038.json` | explainer containment, six windows | 80 / 81 / 70 / 65 | 60 s each | wake-up statistics per window |
| `containment-qnx-20261206-214717.json` | advisor containment, re-run with the shared probe code | 80 / 81 / 70 / 65 | 60 s each | wake-up statistics per window |
| `linux-rt-{idle-20261207-175515,disk-20261207-181047,mem-20261207-180539,load-20261207-180031}.json` | Linux timing, RT kernel as installed | 80 / 81 / 70 / 65 | 300 s | clock, temperature, throttle, core-3 interrupts and preflight: yes |
| `linux-rt-tuned-{idle-20261207-183823,disk-20261207-183159,mem-20261207-182651,load-20261207-182143}.json` | Linux timing, core 3 isolated (`rt-tune.sh on`) | 80 / 81 / 70 / 65 | 300 s | the same |
| `linux-rt-tuned-llm-20261207-212601.json`, `-213109.json`, `-213617.json` (+ `.llm.log`) | Linux timing with the language model on cores 0-2 | 80 / 81 / 70 / 65 | 300 s | the same |
| `advisor-demo-linux-20261207-214155.log` | advisor end to end on fake faults | 80 / 81 / 70 / 65 | | not applicable |
| `containment-linux-20261207-220114.json`, `containment-linux-explainer-20261207-220723.json` | advisor and explainer containment on Linux | 80 / 81 / 70 / 65 | 60 s each | wake-up statistics per window |
| `linux-rt-tuned-soak-20261207-233148.json` | Linux 8-hour soak, memory load only, core 3 isolated | 80 / 81 / 70 / 65 | 28,800 s | clock, temperature, throttle, core-3 interrupts and preflight: yes |
| `linux-i2c-driver-20261207-221520.txt` | where Linux's driver for I2C bus 1 runs (kernel module, kernel-thread interrupt handler) | not relevant | | not applicable |
| `wake-trace-qnx-20261208-233531.md` (+ `.json`, `.kev.gz`) | kernel trace under full load: what runs on core 3 when the loop wakes late (bootloader 2026-05-26, clock not recorded, most likely 2400 MHz: see the file) | 80 / 81 / 70 / 65 | 5.7 s | not applicable |
| `qnx-tuned-load-20261209-054936.json`, `qnx-tuned-idle-20261209-055456.json`, `qnx-load-20261209-061811.json`, `qnx-idle-20261209-062325.json` | same-bootloader comparison, QNX: tuned and stock (bootloader 2026-05-26, `arm_freq=1500`) | 80 / 81 / 70 / 65 | 300 s | clock, temperature, throttle and preflight (display stack and driver runmask): yes |
| `linux-rt-tuned-load-20261209-010700.json`, `linux-rt-tuned-idle-20261209-011212.json` | same-bootloader comparison, Linux tuned (bootloader 2026-05-26 in the preflight report, `arm_freq=1500`) | 80 / 81 / 70 / 65 | 300 s | clock, temperature, throttle, core-3 interrupts and preflight: yes |
| `containment-qnx-20261209-064314.json`, `containment-qnx-explainer-20261209-065336.json` | advisor and explainer containment with the priority cap, `qnx-tuned` (checked by hand before, on the same boot; the files do not record it) | 80 / 81 / 70 / 65 | 60 s each | wake-up statistics per window |
| `staleprobe-qnx-20261209-080747.txt` | why the loop sees degraded cycles: `staleprobe 300` (core 2, FIFO 79, read-only) beside the fake-servo stack, `qnx-tuned`, with the loop's counters before and after and QNX's clock tick (`nsec_inc`) | 80 / 81 / 70 / 65 | 300 s | clock and throttle before and after |
| `qnx-tuned-load-20261209-153137.json`, `qnx-tuned-idle-20261209-153646.json`, `linux-rt-tuned-load-20261209-161130.json`, `linux-rt-tuned-idle-20261209-161638.json` | the same-bootloader tuned runs again, with the loop's bounded sample read (commit 7aecea6); these are the README's tuned rows; the earlier Dec 9 tuned files above are the before | 80 / 81 / 70 / 65 | 300 s | as the runs they repeat |
| `staleprobe-linux-20261209-163215.txt` | `staleprobe 300` beside the fake-servo stack on `linux-rt-tuned` (stack not armed: the arm step used the QNX path; the loop's counters are in the file) | 80 / 81 / 70 / 65 | 300 s | clock and throttle before and after |
| `qnx-tuned-soak-20261211-074305.json` | 8-hour soak, memory load only, `qnx-tuned` (display stack off core 3), bootloader 2026/05/26, after the sample-read fix (the README soak) | 80 / 81 / 70 / 65 | 28,800 s | clock, temperature, throttle and preflight: yes |
| `detect-qnx-real-20261210-230409.log` (+ `.csv`) | the advisor on the real joint, first servo, after the feedback rewiring; the README's "reads high under current" figure | 80 / 81 / 70 / 65 | 1 kHz recording | not applicable; advisor calibrated for the first servo |
| `detect-qnx-real-20261211-002242.log`, `detect-qnx-real-20261211-003737.log` (+ `.csv`) | hand trials, first servo: `002242` kept but not used (a second advisor was also sending advice), `003737` the README's 9 of 9 | 80 / 81 / 70 / 65 | 1 kHz recording | not applicable; first servo's calibration |
| `faults-qnx-real-20261211-003217.json`, `faults-qnx-real-20261211-004905.json` + `e2-qnx-real-20261211-004905.vcd.gz` | real-joint fault campaign before the I2C controller fix (the I2C faults cut the outputs) | 80 / 81 / 70 / 65 | per fault | not applicable |
| `i2c-recover-qnx-real-20261211-163553.log`, `faults-qnx-real-20261211-163553.json` | the I2C bus driver's faults only, with `i2c_recover` starting the driver (commit 9e9a619) | 80 / 81 / 70 / 65 | per fault | not applicable |
| `faults-qnx-real-20261211-163713.json` + `e2-qnx-real-20261211-163713.vcd.gz` | real-joint fault campaign, 80 faults, with `i2c_recover`, recorded by the logic analyzer (D3 the servo pulse); the README table | 80 / 81 / 70 / 65 | per fault | not applicable |
| `detect-qnx-real-20261211-173507.log` (+ `.csv`) | 600 s with no hand, first servo, hunting (12 false alarms) | 80 / 81 / 70 / 65 | 1 kHz recording | not applicable; first servo's calibration |
| `detect-qnx-real-20261211-185047.log` (+ `.csv`) | 600 s with no hand, second servo, horn as first fitted | 80 / 81 / 70 / 65 | 1 kHz recording | not applicable; `jointcal` and advisor calibration redone for the second servo |
| `detect-qnx-real-20261211-205024.log`, `detect-qnx-real-20261211-223104.log`, `detect-qnx-real-20261211-223850.log`, `detect-qnx-real-20261211-224358.log` (+ `.csv`) | second servo, horn re-seated: 600 s with no hand, then the hand runs (`224358` the README's 5 of 5) | 80 / 81 / 70 / 65 | 1 kHz recording | not applicable; advisor recalibrated after the horn was re-seated |

The final timing runs (300 s, both kernels) use the current harness and priorities and record everything listed at the top of this page.

