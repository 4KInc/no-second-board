#include "ul_status.h"

#include <stdio.h>
#include <string.h>

void ul_views_attach(struct ul_views *v)
{
    if (!v->smp)
        v->smp = ul_shm_attach(UL_SHM_SAMPLES, sizeof(*v->smp), 0);
    if (!v->cmd)
        v->cmd = ul_shm_attach(UL_SHM_COMMANDS, sizeof(*v->cmd), 0);
    if (!v->sup)
        v->sup = ul_shm_attach(UL_SHM_SUPERVISOR, sizeof(*v->sup), 0);
    if (!v->spt)
        v->spt = ul_shm_attach(UL_SHM_SETPOINT, sizeof(*v->spt), 0);
}

static unsigned percentile_us(const struct ul_stats *st, double q)
{
    uint64_t total = 0;
    for (unsigned i = 0; i <= UL_HIST_US; i++)
        total += atomic_load(&st->hist_wake_us[i]);
    if (total == 0)
        return 0;
    uint64_t want = (uint64_t)(q * (double)total);
    if (want == 0)
        want = 1;
    uint64_t acc = 0;
    for (unsigned i = 0; i <= UL_HIST_US; i++) {
        acc += atomic_load(&st->hist_wake_us[i]);
        if (acc >= want)
            return i;
    }
    return UL_HIST_US;
}

const char *ul_trip_name(unsigned trip)
{
    switch (trip) {
    case UL_TRIP_NONE: return "none";
    case UL_TRIP_BOOT: return "start-up";
    case UL_TRIP_HEARTBEAT: return "heartbeat lost";
    case UL_TRIP_LOOP_REQUEST: return "loop requested safe";
    case UL_TRIP_ANGLE_IMPLAUSIBLE: return "angle_implausible";
    default: return "?";
    }
}

void ul_snapshot_take(const struct ul_views *v, struct ul_snapshot *s)
{
    memset(s, 0, sizeof(*s));
    uint64_t now = ul_now_ns();
    if (v->cmd) {
        const struct ul_stats *st = &v->cmd->stats;
        s->have_loop = true;
        s->cycles = atomic_load(&st->cycles);
        s->misses = atomic_load(&st->misses);
        s->degraded = atomic_load(&st->degraded);
        s->safe_requests = atomic_load(&st->safe_requests);
        s->hb_fail = atomic_load(&st->hb_fail);
        s->wake_max_ns = atomic_load(&st->wake_max_ns);
        s->work_max_ns = atomic_load(&st->work_max_ns);
        uint64_t started = atomic_load(&st->started_ns);
        s->run_ns = started && now > started ? now - started : 0;
        s->wake_p99_us = percentile_us(st, 0.99);
        s->wake_p999_us = percentile_us(st, 0.999);
        s->ref_mdeg = atomic_load(&v->cmd->ref_mdeg);
        s->pid_loop = atomic_load(&v->cmd->hdr.pid);
    }
    if (v->smp) {
        struct ul_sample smp;
        if (ul_sample_read(&v->smp->sample, &smp, 8)) {
            s->have_sample = true;
            s->pos_mdeg = smp.pos_mdeg;
            s->current_ma = smp.current_ma;
            s->sample_age_ns = now > smp.t_ns ? now - smp.t_ns : 0;
        }
        s->pid_jointd = atomic_load(&v->smp->hdr.pid);
    }
    if (v->sup) {
        s->have_sup = true;
        s->oe_on = atomic_load(&v->sup->oe_safe) == 0;
        s->last_trip = atomic_load(&v->sup->last_trip);
        s->trips = atomic_load(&v->sup->trips);
        s->arms = atomic_load(&v->sup->arms);
        s->arm_refused = atomic_load(&v->sup->arm_refused);
        s->trip_ns = atomic_load(&v->sup->trip_ns);
        s->pid_watchdog = atomic_load(&v->sup->hdr.pid);
    }
    if (v->spt) {
        s->have_spt = true;
        s->setpoint_mdeg = atomic_load(&v->spt->setpoint_mdeg);
        s->pid_loopd = atomic_load(&v->spt->hdr.pid);
    }
}

int ul_snapshot_json(const struct ul_snapshot *s, char *buf, size_t n)
{
    char cur[16];
    if (s->current_ma == UL_CURRENT_UNKNOWN)
        snprintf(cur, sizeof(cur), "null");
    else
        snprintf(cur, sizeof(cur), "%d", s->current_ma);
    return snprintf(buf, n,
                    "{\"cycles\":%llu,\"missed\":%llu,\"degraded\":%llu,\"safe_requests\":%llu,\"hb_fail\":%llu,"
                    "\"wake_max_us\":%llu,\"wake_p99_us\":%u,\"wake_p999_us\":%u,\"work_max_us\":%llu,\"run_s\":%llu,"
                    "\"outputs\":\"%s\",\"last_trip\":\"%s\",\"trips\":%llu,\"trip_ns\":%llu,\"arms\":%llu,\"arm_refused\":%llu,"
                    "\"setpoint_mdeg\":%d,\"ref_mdeg\":%d,\"pos_mdeg\":%d,\"current_ma\":%s,\"sample_age_us\":%s%llu,"
                    "\"pid\":{\"control_loop\":%d,\"jointd\":%d,\"watchdog\":%d,\"loopd\":%d}}\n",
                    (unsigned long long)s->cycles, (unsigned long long)s->misses, (unsigned long long)s->degraded,
                    (unsigned long long)s->safe_requests, (unsigned long long)s->hb_fail,
                    (unsigned long long)(s->wake_max_ns / 1000), s->wake_p99_us, s->wake_p999_us,
                    (unsigned long long)(s->work_max_ns / 1000), (unsigned long long)(s->run_ns / 1000000000ull),
                    s->oe_on ? "on" : "safe", ul_trip_name(s->last_trip), (unsigned long long)s->trips,
                    (unsigned long long)s->trip_ns, (unsigned long long)s->arms, (unsigned long long)s->arm_refused, s->setpoint_mdeg, s->ref_mdeg,
                    s->pos_mdeg, cur, s->have_sample ? "" : "-",
                    (unsigned long long)(s->have_sample ? s->sample_age_ns / 1000 : 1), s->pid_loop, s->pid_jointd,
                    s->pid_watchdog, s->pid_loopd);
}

int ul_snapshot_line(const struct ul_snapshot *s, char *buf, size_t n)
{
    char age[32], cur[24];
    if (s->current_ma == UL_CURRENT_UNKNOWN)
        snprintf(cur, sizeof(cur), "? mA");
    else
        snprintf(cur, sizeof(cur), "%d mA", s->current_ma);
    if (s->have_sample)
        snprintf(age, sizeof(age), "%llu us", (unsigned long long)(s->sample_age_ns / 1000));
    else
        snprintf(age, sizeof(age), "n/a");
    return snprintf(buf, n,
                    "cycles %llu  missed %llu  degraded %llu  outputs %s (%s, trips %llu, arms %llu)  "
                    "wake max %llu us p99 %u us  work max %llu us  sample age %s  sp %d.%03d ref %d.%03d pos %d.%03d deg  %s\n",
                    (unsigned long long)s->cycles, (unsigned long long)s->misses, (unsigned long long)s->degraded,
                    s->oe_on ? "ON" : "SAFE", ul_trip_name(s->last_trip), (unsigned long long)s->trips,
                    (unsigned long long)s->arms, (unsigned long long)(s->wake_max_ns / 1000), s->wake_p99_us,
                    (unsigned long long)(s->work_max_ns / 1000), age, s->setpoint_mdeg / 1000,
                    s->setpoint_mdeg % 1000, s->ref_mdeg / 1000, s->ref_mdeg % 1000, s->pos_mdeg / 1000,
                    s->pos_mdeg % 1000, cur);
}
