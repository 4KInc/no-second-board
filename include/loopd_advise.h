/*
 * loopd's advise node: the only way the AI advisor can influence the joint.
 * Pure logic (no OS calls), tested on the host (tests/test_loopd_advise.c).
 *
 * Two commands, one per write:
 *   HOLD           setpoint := the loop's current reference, so the joint stops
 *                  where it is commanded to be right now. The first HOLD after an
 *                  operator setpoint starts an episode and fixes its anchor there.
 *   BACKOFF <deg>  setpoint += deg, only inside an episode, and only while the
 *                  result stays within ADVISE_BACKOFF_MAX_MDEG of the anchor, so
 *                  repeated BACKOFFs cannot walk the arm away.
 * An operator setpoint ends the episode. Nothing else is accepted: the advisor
 * can stop the arm and move it back a few degrees, never send it somewhere.
 *
 * Rate limit: a token bucket of ADVISE_BURST, refilled at ADVISE_RATE_PER_S.
 * Every write costs a token, malformed ones too.
 *
 * Errors (returned to the writer):
 *   EAGAIN  over the rate limit
 *   EINVAL  not HOLD / BACKOFF <number>, or BACKOFF outside an episode
 *   ERANGE  BACKOFF of 0 or more than the limit, or a target outside the band
 *           around the anchor or outside the servo's range
 */
#ifndef LOOPD_ADVISE_H
#define LOOPD_ADVISE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ADVISE_RATE_PER_S        10
#define ADVISE_BURST             3
#define ADVISE_BACKOFF_MAX_MDEG  5000

struct advise_state {
    double tokens;
    uint64_t tokens_t_ns;
    bool episode;
    int32_t anchor_mdeg;
    uint64_t holds, backoffs;
    uint64_t rej_rate, rej_invalid, rej_no_hold, rej_range;
    int last_err;
};

void advise_init(struct advise_state *a, uint64_t now_ns);
/* the operator wrote a setpoint: any advice episode is over */
void advise_operator_setpoint(struct advise_state *a);
/* Apply one write. ref_mdeg: the loop's current reference (have_ref false if
 * the loop is not running: HOLD then holds the current setpoint). On success
 * returns 0 and sets *new_setpoint; otherwise an errno value. */
int advise_apply(struct advise_state *a, const char *text, uint64_t now_ns, int32_t setpoint_mdeg, bool have_ref,
                 int32_t ref_mdeg, int32_t *new_setpoint);
int advise_json(const struct advise_state *a, char *buf, size_t size);

#endif
