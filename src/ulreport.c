/*
 * ulreport: the result of one comparison run, as one JSON document.
 * Same program on QNX and Linux.
 *
 *   ulreport -S base.txt                       save the counters now (start of the window)
 *   ulreport -b base.txt -l label -p profile   JSON for the window since base.txt
 *
 * The window excludes the stack's start-up: only what happened between the two
 * calls counts. Percentiles come from the loop's own 1 us wake-up histogram
 * (0..999 us, then one overflow bucket). The loop's whole-run worst wake-up is
 * reported too, labelled as such, because a maximum cannot be windowed.
 *
 * Wake-up = how late the loop started its cycle after the tick was due, timed
 * by the loop itself on CLOCK_MONOTONIC. The logic analyzer on the timing pin
 * is the outside check of the same thing.
 */
#include "ul_status.h"

#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>

#define NB (UL_HIST_US + 1)

struct counts {
    uint64_t cycles, misses, degraded, hb_fail, trips;
    uint64_t hist[NB];
};

static void take(const struct ul_views *v, struct counts *c)
{
    memset(c, 0, sizeof(*c));
    const struct ul_stats *st = &v->cmd->stats;
    c->cycles = atomic_load(&st->cycles);
    c->misses = atomic_load(&st->misses);
    c->degraded = atomic_load(&st->degraded);
    c->hb_fail = atomic_load(&st->hb_fail);
    c->trips = v->sup ? atomic_load(&v->sup->trips) : 0;
    for (unsigned i = 0; i < NB; i++)
        c->hist[i] = atomic_load(&st->hist_wake_us[i]);
}

static int save(const char *path, const struct counts *c)
{
    FILE *f = fopen(path, "w");
    if (!f)
        return -1;
    fprintf(f, "%llu %llu %llu %llu %llu\n", (unsigned long long)c->cycles, (unsigned long long)c->misses,
            (unsigned long long)c->degraded, (unsigned long long)c->hb_fail, (unsigned long long)c->trips);
    for (unsigned i = 0; i < NB; i++)
        fprintf(f, "%llu\n", (unsigned long long)c->hist[i]);
    return fclose(f);
}

static int load(const char *path, struct counts *c)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    unsigned long long v[5];
    int ok = fscanf(f, "%llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4]) == 5;
    c->cycles = v[0], c->misses = v[1], c->degraded = v[2], c->hb_fail = v[3], c->trips = v[4];
    for (unsigned i = 0; ok && i < NB; i++) {
        unsigned long long h;
        ok = fscanf(f, "%llu", &h) == 1;
        c->hist[i] = h;
    }
    fclose(f);
    return ok ? 0 : -1;
}

/* Smallest bucket b with count(<= b) >= q * total. */
static int pct(const uint64_t *h, uint64_t total, double q)
{
    if (total == 0)
        return -1;
    uint64_t want = (uint64_t)(q * (double)total + 0.999999);
    if (want == 0)
        want = 1;
    uint64_t acc = 0;
    for (unsigned i = 0; i < NB; i++) {
        acc += h[i];
        if (acc >= want)
            return (int)i;
    }
    return UL_HIST_US;
}

static void read_line(const char *path, char *out, size_t n)
{
    out[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    if (fgets(out, (int)n, f)) {
        size_t l = strlen(out);
        while (l && (out[l - 1] == '\n' || out[l - 1] == ' '))
            out[--l] = '\0';
    }
    fclose(f);
}

/* The kernel command line is published with the results; drop anything that
 * identifies the board or the card (MAC addresses, serials, UUIDs, VM ids). */
static void redact_cmdline(char *s)
{
    char out[1024];
    size_t o = 0;
    out[0] = '\0';
    for (char *tok = strtok(s, " "); tok; tok = strtok(NULL, " ")) {
        char *eq = strchr(tok, '=');
        char key[128] = "";
        if (eq) {
            size_t kl = (size_t)(eq - tok) < sizeof(key) - 1 ? (size_t)(eq - tok) : sizeof(key) - 1;
            for (size_t i = 0; i < kl; i++)
                key[i] = (char)((tok[i] >= 'A' && tok[i] <= 'Z') ? tok[i] - 'A' + 'a' : tok[i]);
            key[kl] = '\0';
        }
        bool secret = eq && (strstr(key, "mac") || strstr(key, "serial") || strstr(key, "uuid") ||
                                   (strlen(key) >= 2 && strcmp(key + strlen(key) - 2, "id") == 0));
        bool uuid_val = eq && (strstr(eq, "UUID=") || strstr(eq, "uuid="));
        int n = (secret || uuid_val) ? snprintf(out + o, sizeof(out) - o, "%s%.*s=<redacted>", o ? " " : "",
                                               (int)(eq - tok), tok)
                                     : snprintf(out + o, sizeof(out) - o, "%s%s", o ? " " : "", tok);
        if (n < 0 || (size_t)n >= sizeof(out) - o)
            break;
        o += (size_t)n;
    }
    strcpy(s, out);
}

static void json_str(const char *s)
{
    putchar('"');
    for (; *s; s++) {
        if (*s == '"' || *s == '\\')
            printf("\\%c", *s);
        else if ((unsigned char)*s < 0x20)
            printf("\\u%04x", *s);
        else
            putchar(*s);
    }
    putchar('"');
}

int main(int argc, char **argv)
{
    const char *save_path = NULL, *base_path = NULL, *label = "run", *profile = "?";
    int opt;
    while ((opt = getopt(argc, argv, "S:b:l:p:h")) != -1) {
        switch (opt) {
        case 'S': save_path = optarg; break;
        case 'b': base_path = optarg; break;
        case 'l': label = optarg; break;
        case 'p': profile = optarg; break;
        default:
            fprintf(stderr, "usage: %s -S base.txt | -b base.txt [-l label] [-p profile]\n", argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }
    struct ul_views v = { 0 };
    ul_views_attach(&v);
    if (!v.cmd) {
        fprintf(stderr, "ulreport: the loop is not running\n");
        return 1;
    }
    struct counts now;
    take(&v, &now);
    if (save_path) {
        if (save(save_path, &now) != 0) {
            perror("ulreport: save");
            return 1;
        }
        return 0;
    }
    struct counts base;
    memset(&base, 0, sizeof(base));
    if (base_path && load(base_path, &base) != 0) {
        fprintf(stderr, "ulreport: cannot read %s\n", base_path);
        return 1;
    }

    uint64_t h[NB], total = 0;
    int max_bucket = -1;
    for (unsigned i = 0; i < NB; i++) {
        h[i] = now.hist[i] >= base.hist[i] ? now.hist[i] - base.hist[i] : 0;
        total += h[i];
        if (h[i])
            max_bucket = (int)i;
    }

    struct utsname u;
    uname(&u);
    char cmdline[1024], gov[64], freq[64];
    read_line("/proc/cmdline", cmdline, sizeof(cmdline));
    redact_cmdline(cmdline);
    read_line("/sys/devices/system/cpu/cpu3/cpufreq/scaling_governor", gov, sizeof(gov));
    read_line("/sys/devices/system/cpu/cpu3/cpufreq/scaling_cur_freq", freq, sizeof(freq));

    printf("{\n  \"label\": ");
    json_str(label);
    printf(",\n  \"profile\": ");
    json_str(profile);
    printf(",\n  \"kernel\": {\"sysname\": ");
    json_str(u.sysname);
    printf(", \"release\": ");
    json_str(u.release);
    printf(", \"version\": ");
    json_str(u.version);
    printf(", \"machine\": ");
    json_str(u.machine);
    printf(", \"cmdline\": ");
    json_str(cmdline);
    printf(", \"governor\": ");
    json_str(gov);
    printf(", \"cpu3_khz\": ");
    json_str(freq);
    printf("},\n");
    printf("  \"period_us\": %llu,\n", (unsigned long long)(UL_PERIOD_NS / 1000));
    printf("  \"window\": {\"cycles\": %llu, \"missed\": %llu, \"degraded\": %llu, \"hb_fail\": %llu, \"trips\": %llu},\n",
           (unsigned long long)(now.cycles - base.cycles), (unsigned long long)(now.misses - base.misses),
           (unsigned long long)(now.degraded - base.degraded), (unsigned long long)(now.hb_fail - base.hb_fail),
           (unsigned long long)(now.trips - base.trips));
    printf("  \"wake_us\": {\"p50\": %d, \"p90\": %d, \"p99\": %d, \"p99_9\": %d, \"p99_99\": %d, \"max_bucket\": %d, "
           "\"over_%u\": %llu},\n",
           pct(h, total, 0.5), pct(h, total, 0.9), pct(h, total, 0.99), pct(h, total, 0.999), pct(h, total, 0.9999),
           max_bucket, UL_HIST_US, (unsigned long long)h[UL_HIST_US]);
    printf("  \"whole_run\": {\"wake_max_us\": %llu, \"work_max_us\": %llu},\n",
           (unsigned long long)(atomic_load(&v.cmd->stats.wake_max_ns) / 1000),
           (unsigned long long)(atomic_load(&v.cmd->stats.work_max_ns) / 1000));
    printf("  \"hist_us\": [");
    bool first = true;
    for (unsigned i = 0; i < NB; i++) {
        if (!h[i])
            continue;
        printf("%s[%u, %llu]", first ? "" : ", ", i, (unsigned long long)h[i]);
        first = false;
    }
    printf("]\n}\n");
    return 0;
}
