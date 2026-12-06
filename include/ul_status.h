/* A consistent-enough snapshot of all four shared objects, for loopd and ulstat. */
#ifndef UL_STATUS_H
#define UL_STATUS_H

#include "ul_shm.h"

#include <stddef.h>

struct ul_views {
    const struct ul_samples_shm *smp;
    const struct ul_commands_shm *cmd;
    const struct ul_supervisor_shm *sup;
    const struct ul_setpoint_shm *spt;
};

/* Map whichever objects exist now (read-only, no waiting). */
void ul_views_attach(struct ul_views *v);

struct ul_snapshot {
    bool have_loop, have_sample, have_sup, have_spt;
    uint64_t cycles, misses, degraded, safe_requests, hb_fail;
    uint64_t wake_max_ns, work_max_ns, run_ns;
    unsigned wake_p99_us, wake_p999_us;
    bool oe_on;
    unsigned last_trip;
    uint64_t trips, arms, arm_refused, trip_ns;
    int32_t setpoint_mdeg, ref_mdeg, pos_mdeg, current_ma;
    uint64_t sample_age_ns;
    int32_t pid_loop, pid_jointd, pid_watchdog, pid_loopd;
};

void ul_snapshot_take(const struct ul_views *v, struct ul_snapshot *s);
/* One line of JSON (for /dev/loop/status and the dashboard bridge). Returns length. */
int ul_snapshot_json(const struct ul_snapshot *s, char *buf, size_t n);
/* One human-readable line. Returns length. */
int ul_snapshot_line(const struct ul_snapshot *s, char *buf, size_t n);
const char *ul_trip_name(unsigned trip);

#endif
