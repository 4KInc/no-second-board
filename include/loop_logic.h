/*
 * The control decision for one cycle, with no I/O and no OS calls, so it can
 * be unit-tested on any host (tests/test_loop_logic.c).
 */
#ifndef LOOP_LOGIC_H
#define LOOP_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

struct ul_ctl {
    /* gains in parts per thousand */
    int32_t kp_milli;
    int32_t ki_milli;
    int64_t integ;          /* sum of error, mdeg * cycles, clamped */
    int64_t integ_limit;
    uint32_t stale_run;     /* consecutive stale cycles */
    uint32_t fresh_run;     /* consecutive fresh cycles */
    bool safe;              /* loop is requesting the safe state */
    uint32_t safe_reason;   /* enum ul_safe (ul_shm.h) while safe */
    int32_t ref;            /* rate-limited reference, moves toward the setpoint */
    int32_t last_target;    /* held while input is stale */
};

struct ul_step_in {
    bool have_sample;       /* a consistent sample was read this cycle */
    int32_t pos_mdeg;
    uint64_t sample_t_ns;
    uint64_t now_ns;
    int32_t setpoint_mdeg;  /* from loopd, already range-checked there */
    bool outputs_on;        /* watchdog has the servo powered (armed) */
    bool angle_implausible; /* jointd: the angle readings are implausible (angle_check.h) */
};

struct ul_step_out {
    bool stale;
    bool enter_safe;        /* safe state requested this cycle */
    bool leave_safe;        /* request released this cycle */
    bool write_command;     /* false while stale: hold, never command from blind data */
    int32_t target_mdeg;
    int32_t ref_mdeg;
};

void ul_ctl_init(struct ul_ctl *c, int32_t start_mdeg);
void ul_ctl_step(struct ul_ctl *c, const struct ul_step_in *in, struct ul_step_out *out);

#endif
