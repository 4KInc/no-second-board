/*
 * ai_advisor: watches the joint and asks loopd to HOLD (or back off a few
 * degrees) when the servo current says something is wrong. Same source on QNX
 * and Linux. Never in the loop's path: it reads the shared memory read-only
 * and its only output is /dev/loop/advise (the loopd socket on Linux), which
 * accepts HOLD and BACKOFF <=5 deg, at most 10/s. If it crashes, hangs or
 * spins, the loop does not notice; the containment tests show that.
 *
 *   ai_advisor -c <seconds> [-s file]   calibrate live for <seconds> (run
 *                                       advisor-calibrate.sh meanwhile), save
 *                                       the calibration windows to file, then watch
 *   ai_advisor -l <file>                load a saved calibration, then watch
 *   options: -A capped adaptation (default frozen), -n dry run (judge, never
 *            send), -r <Hz> sampling rate (default 100), -q quiet status
 *
 * Model and detector: advisor_model.h (host-tested). Output: one JSON line per
 * event (alarm raised or cleared, advice sent and loopd's answer), plus a
 * status line every 10 s.
 */
#include "advisor_model.h"
#include "os.h"
#include "ul_status.h"

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAL_CAP 20000 /* windows: over 30 min at 10 per second */

static struct adv_window g_cal[CAL_CAP];
static volatile sig_atomic_t g_stop;
static void on_signal(int s) { (void)s; g_stop = 1; }

static bool save_cal(const char *path, const struct adv_window *w, unsigned n)
{
    FILE *f = fopen(path, "w");
    if (!f)
        return false;
    fprintf(f, "# ai_advisor calibration: pos_deg ref_deg ref_dps current_ma\n");
    for (unsigned i = 0; i < n; i++)
        fprintf(f, "%.3f %.3f %.3f %.2f\n", w[i].pos_deg, w[i].ref_deg, w[i].ref_dps, w[i].current_ma);
    return fclose(f) == 0;
}

static unsigned load_cal(const char *path, struct adv_model *m)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    char line[160];
    unsigned n = 0;
    while (fgets(line, sizeof(line), f)) {
        struct adv_window w = { .armed = true };
        if (line[0] == '#' || sscanf(line, "%lf %lf %lf %lf", &w.pos_deg, &w.ref_deg, &w.ref_dps, &w.current_ma) != 4)
            continue;
        if (adv_calibrate_add(m, &w))
            n++;
    }
    fclose(f);
    return n;
}

static const char *ename(int e)
{
    switch (e) {
    case 0: return "ok";
    case EACCES: return "EACCES";
    case EAGAIN: return "EAGAIN";
    case EINVAL: return "EINVAL";
    case ERANGE: return "ERANGE";
    case ENOENT: return "ENOENT";
    default: return strerror(e);
    }
}

int main(int argc, char **argv)
{
    const char *save = NULL, *load = NULL;
    double cal_s = 0;
    unsigned hz = 100;
    bool dry = false, capped = false, quiet = false;
    int opt;
    while ((opt = getopt(argc, argv, "c:s:l:Anr:qh")) != -1) {
        switch (opt) {
        case 'c': cal_s = atof(optarg); break;
        case 's': save = optarg; break;
        case 'l': load = optarg; break;
        case 'A': capped = true; break;
        case 'n': dry = true; break;
        case 'r': hz = (unsigned)atoi(optarg); break;
        case 'q': quiet = true; break;
        default:
            fprintf(stderr, "usage: %s (-c seconds [-s file] | -l file) [-A] [-n] [-r Hz] [-q]\n", argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }
    if ((cal_s <= 0) == (load == NULL) || hz < 20 || hz > 500) {
        fprintf(stderr, "ai_advisor: give either -c <seconds> or -l <file>; -r 20..500\n");
        return 2;
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    static struct adv_stat stat;
    struct adv_backend be;
    struct adv_config cfg;
    adv_config_default(&cfg);
    cfg.adapt = capped ? ADV_ADAPT_CAPPED : ADV_ADAPT_FROZEN;
    adv_stat_init(&stat, &be, cfg.min_n);
    static struct adv_model m;
    adv_init(&m, &cfg, be, g_cal, CAL_CAP);

    if (load) {
        unsigned n = load_cal(load, &m);
        if (!adv_calibrate_finish(&m)) {
            fprintf(stderr, "ai_advisor: calibration %s unusable (%u windows)\n", load, n);
            return 1;
        }
        printf("{\"event\": \"calibrated\", \"from\": \"%s\", \"windows\": %u}\n", load, n);
    }

    struct ul_views v = { 0 };
    struct os_tick tick;
    if (os_tick_start(&tick, 0, 1000000000ull / hz, 10) != 0) {
        perror("ai_advisor: tick");
        return 1;
    }
    printf("{\"event\": \"start\", \"os\": \"%s\", \"pid\": %d, \"uid\": %d, \"hz\": %u, \"mode\": \"%s\", "
           "\"adapt\": \"%s\", \"dry_run\": %s}\n",
           OS_NAME, (int)getpid(), (int)getuid(), hz, load ? "watch" : "calibrate", capped ? "capped" : "frozen",
           dry ? "true" : "false");
    fflush(stdout);

    struct adv_accum acc;
    adv_accum_reset(&acc);
    uint64_t t0 = ul_now_ns(), next_status = t0 + 10000000000ull, cal_end = t0 + (uint64_t)(cal_s * 1e9);
    unsigned windows = 0, sent = 0, refused = 0;
    bool prev[ADV_ALARMS] = { 0 };
    double max_z = 0;
    uint32_t last_n = 0;

    while (!g_stop) {
        if (os_tick_wait(&tick) != 0)
            continue;
        os_tick_drain(&tick);
        ul_views_attach(&v);
        if (!v.smp || !v.cmd || !v.sup)
            continue;
        struct ul_sample s;
        if (!ul_sample_read(&v.smp->sample, &s, 8) || s.n == last_n || s.current_ma == UL_CURRENT_UNKNOWN)
            continue;
        last_n = s.n;
        uint64_t now = ul_now_ns();
        bool armed = atomic_load(&v.sup->oe_safe) == 0;
        double ref = atomic_load(&v.cmd->ref_mdeg) / 1000.0;
        adv_accum_add(&acc, s.t_ns / 1e9, s.pos_mdeg / 1000.0, ref, s.current_ma, armed);
        if (acc.n < hz / 10)
            continue;
        struct adv_window w;
        if (!adv_accum_take(&acc, &w))
            continue;
        windows++;

        if (!m.calibrated) {
            if (w.armed)
                adv_calibrate_add(&m, &w);
            if (now < cal_end)
                continue;
            if (!adv_calibrate_finish(&m)) {
                fprintf(stderr, "ai_advisor: calibration unusable (%u windows); was the sweep running?\n", m.cal_n);
                return 1;
            }
            if (save && !save_cal(save, g_cal, m.cal_n))
                fprintf(stderr, "ai_advisor: could not save %s: %s\n", save, strerror(errno));
            printf("{\"event\": \"calibrated\", \"windows\": %u, \"saved\": \"%s\"}\n", m.cal_n, save ? save : "");
            fflush(stdout);
            continue;
        }

        struct adv_verdict vd;
        adv_step(&m, &w, &vd);
        if (vd.z > max_z)
            max_z = vd.z;
        for (int k = 0; k < ADV_ALARMS; k++)
            if (vd.alarm[k] != prev[k]) {
                printf("{\"event\": \"%s\", \"alarm\": \"%s\", \"t_ns\": %llu, \"t_s\": %.1f, \"pos_deg\": %.1f, \"current_ma\": %.1f, "
                       "\"expected_ma\": %.1f, \"z\": %.1f, \"cell\": %d, \"global_model\": %s}\n",
                       vd.alarm[k] ? "raised" : "cleared", adv_alarm_name(k), (unsigned long long)now, (now - t0) / 1e9, w.pos_deg,
                       w.current_ma, vd.expected_ma, vd.z, vd.cell, vd.cell_fallback ? "true" : "false");
                prev[k] = vd.alarm[k];
            }
        if (vd.action != ADV_ACT_NONE) {
            char text[32];
            if (vd.action == ADV_ACT_HOLD)
                snprintf(text, sizeof(text), "HOLD");
            else
                snprintf(text, sizeof(text), "BACKOFF %.1f", vd.backoff_deg);
            int e = dry ? 0 : os_loopd_call("advise", text, NULL, 0);
            sent += e == 0;
            refused += e != 0;
            printf("{\"event\": \"advice\", \"sent\": \"%s\", \"t_ns\": %llu, \"t_s\": %.1f, \"loopd\": \"%s\"%s}\n",
                   text, (unsigned long long)now, (now - t0) / 1e9, ename(e), dry ? ", \"dry_run\": true" : "");
        }
        fflush(stdout);
        if (!quiet && now >= next_status) {
            printf("{\"event\": \"status\", \"t_s\": %.0f, \"windows\": %u, \"advice_sent\": %u, \"advice_refused\": %u, "
                   "\"max_z\": %.2f, \"armed\": %s}\n",
                   (now - t0) / 1e9, windows, sent, refused, max_z, armed ? "true" : "false");
            fflush(stdout);
            next_status = now + 10000000000ull;
            max_z = 0;
        }
    }
    os_tick_stop(&tick);
    return 0;
}
