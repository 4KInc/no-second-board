/* Containment test hooks for the sandboxed AI processes (src/sandbox_probe.c). */
#ifndef SANDBOX_PROBE_H
#define SANDBOX_PROBE_H

#include "ul_status.h"
#include <stdbool.h>

/* errno as its name ("EPERM"), 0 as "ok" */
const char *sp_ename(int e);
/* the calling thread's scheduling as the kernel reports it, e.g. "sporadic 20" */
const char *sp_sched_now(void);
/* Runaway at its worst: FIFO 63 (the top of what non-root may use on QNX), onto
 * the loop's core 3, busy for `secs`; prints a "spin" JSON line, then goes
 * back to its scheduling and to the CPU mask it had (home_mask if that cannot
 * be read). */
void sp_run_away(double secs, unsigned home_mask);
/* Tries every forbidden action and prints one "probe" JSON line with the exact
 * result of each. new_name: a fresh service name to try to register.
 * try_advise: also try to write HOLD to loopd (for a process with no command rights).
 * alloc_mb: an allocation past the process's memory limit. */
void sp_probe(const struct ul_views *v, unsigned home_mask, const char *new_name, bool try_advise, unsigned alloc_mb);

#endif
