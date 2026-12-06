/* Host tests for the advisor's model and detector (include/advisor_model.h).
 * A synthetic joint: current = holding or moving baseline + a gravity-like
 * angle term + a speed term + Gaussian sensor noise, 10 windows per second. */
#include "advisor_model.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define PI_ 3.14159265358979323846

static int failures;
#define CHECK(cond, ...)                                                                                       \
    do {                                                                                                       \
        if (!(cond)) {                                                                                         \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                        \
            printf(__VA_ARGS__);                                                                               \
            printf("\n");                                                                                      \
            failures++;                                                                                        \
        }                                                                                                      \
    } while (0)

/* deterministic noise */
static uint64_t rng = 12345;
static double uni(void)
{
    rng = rng * 6364136223846793005ull + 1442695040888963407ull;
    return ((rng >> 11) + 0.5) / 9007199254740992.0;
}
static double gauss(void) { return sqrt(-2 * log(uni())) * cos(2 * PI_ * uni()); }

#define NOISE_MA 3.0
#define WPS 10 /* windows per second */

static double true_current(double pos, double dps)
{
    double g = 25.0 * sin(pos * PI_ / 180.0);
    if (fabs(dps) <= ADV_MOVING_DPS)
        return 50.0 + g;
    return 62.0 + g + 0.9 * fabs(dps);
}

static struct adv_window win(double pos, double dps, double extra_ma)
{
    struct adv_window w = { .pos_deg = pos, .ref_deg = pos, .ref_dps = dps,
                            .current_ma = true_current(pos, dps) + extra_ma + NOISE_MA * gauss(), .armed = true };
    return w;
}

/* A calibration routine an operator would run: sweeps at 20, 40 and 60 deg/s,
 * four round trips each, then 3 s holds at every bin centre. skip_bin: leave
 * one bin's hold out (-1 = none). */
static void calibrate(struct adv_model *m, int skip_bin)
{
    static const double speeds[] = { 20, 40, 60 };
    for (int s = 0; s < 3; s++)
        for (int trip = 0; trip < 4; trip++)
            for (int dir = 0; dir < 2; dir++) {
                double v = dir ? -speeds[s] : speeds[s];
                for (double pos = dir ? 180 : 0; dir ? pos > 0 : pos < 180; pos += v / WPS) {
                    struct adv_window w = win(pos, v, 0);
                    adv_calibrate_add(m, &w);
                }
            }
    for (int bin = 0; bin < ADV_BINS; bin++) {
        if (bin == skip_bin)
            continue;
        for (int k = 0; k < 3 * WPS; k++) {
            struct adv_window w = win(bin * 10 + 5, 0, 0);
            adv_calibrate_add(m, &w);
        }
    }
}

static struct adv_window cal_store[8192];
static struct adv_stat stat;

static void setup(struct adv_model *m, enum adv_adapt adapt, int skip_bin)
{
    struct adv_config c;
    adv_config_default(&c);
    c.adapt = adapt;
    struct adv_backend b;
    adv_stat_init(&stat, &b, c.min_n);
    adv_init(m, &c, b, cal_store, sizeof(cal_store) / sizeof(cal_store[0]));
    calibrate(m, skip_bin);
    CHECK(adv_calibrate_finish(m), "calibration failed");
}

/* Normal operation: moves between random setpoints at 20-60 deg/s, holds of 1-4 s. */
struct op { double pos, target, dps; int hold_left; };
static struct adv_window op_next(struct op *o, double extra_ma)
{
    if (o->hold_left > 0) {
        o->hold_left--;
        return win(o->pos, 0, extra_ma);
    }
    if (o->dps == 0) {
        o->target = 5 + 170 * uni();
        double sp = 20 + 40 * uni();
        o->dps = o->target > o->pos ? sp : -sp;
    }
    double step = o->dps / WPS;
    if (fabs(o->target - o->pos) <= fabs(step)) {
        o->pos = o->target;
        o->dps = 0;
        o->hold_left = WPS + (int)(3 * WPS * uni());
        return win(o->pos, 0, extra_ma);
    }
    o->pos += step;
    return win(o->pos, o->dps, extra_ma);
}

static void test_learns_curve(void)
{
    struct adv_model m;
    setup(&m, ADV_ADAPT_FROZEN, -1);
    double worst = 0, sum = 0;
    int n = 0, fallbacks = 0;
    for (double pos = 5; pos < 180; pos += 10)
        for (int s = 0; s < 4; s++) {
            double dps = (double[]){ 0, 30, -50, 60 }[s];
            struct adv_window w = win(pos, dps, 0);
            struct adv_verdict v;
            adv_step(&m, &w, &v);
            double e = fabs(v.expected_ma - true_current(pos, dps));
            worst = e > worst ? e : worst;
            sum += e;
            n++;
            fallbacks += v.cell_fallback;
        }
    printf("learns curve: mean |expected - true| %.2f mA, worst %.2f mA over %d cells/speeds, %d fallbacks\n",
           sum / n, worst, n, fallbacks);
    CHECK(sum / n < 2.0, "mean prediction error %.2f mA", sum / n);
    CHECK(worst < 6.0, "worst prediction error %.2f mA", worst);
    CHECK(fallbacks == 0, "%d windows fell back although every cell was calibrated", fallbacks);
}

static void test_no_false_alarm(void)
{
    struct adv_model m;
    setup(&m, ADV_ADAPT_FROZEN, -1);
    struct op o = { .pos = 90 };
    int alarms = 0, actions = 0;
    double zmax = 0;
    for (int i = 0; i < 20 * 60 * WPS; i++) { /* 20 minutes */
        struct adv_window w = op_next(&o, 0);
        struct adv_verdict v;
        adv_step(&m, &w, &v);
        for (int k = 0; k < ADV_ALARMS; k++)
            alarms += v.alarm[k];
        actions += v.action != ADV_ACT_NONE;
        zmax = v.z > zmax ? v.z : zmax;
    }
    printf("clean operation: 20 min, %d alarm-windows, %d actions, max z %.2f\n", alarms, actions, zmax);
    CHECK(alarms == 0 && actions == 0, "false alarms on clean data");
}

static void test_obstruction_step(void)
{
    struct adv_model m;
    setup(&m, ADV_ADAPT_FROZEN, -1);
    struct adv_verdict v;
    for (int i = 0; i < 20; i++) {
        struct adv_window w = win(90, 0, 0);
        adv_step(&m, &w, &v);
    }
    int at = -1, holds = 0, backoffs = 0;
    for (int i = 0; i < 30; i++) {
        struct adv_window w = win(90, 0, 40); /* a hand pressing on the arm: +40 mA */
        adv_step(&m, &w, &v);
        if (v.alarm[ADV_OBSTRUCTION] && at < 0)
            at = i + 1;
        holds += v.action == ADV_ACT_HOLD;
        backoffs += v.action == ADV_ACT_BACKOFF;
    }
    printf("obstruction while holding (+40 mA): flagged after %d windows (%d ms), HOLD x%d, BACKOFF x%d\n", at,
           at * 1000 / WPS, holds, backoffs);
    CHECK(at > 0 && at <= 5, "obstruction flagged after %d windows", at);
    CHECK(holds == 1, "expected exactly one HOLD, got %d", holds);
    CHECK(backoffs == 0, "BACKOFF for an obstruction that did not begin as a stall while driving");
    /* clears after the hand is removed */
    for (int i = 0; i < 10; i++) {
        struct adv_window w = win(90, 0, 0);
        adv_step(&m, &w, &v);
    }
    CHECK(!v.alarm[ADV_OBSTRUCTION], "obstruction did not clear");
}

/* Driving up into a fixed object: motion stops, error grows, current rises.
 * HOLD first; the servo keeps pushing at a standstill; then one BACKOFF away. */
static void test_stall_then_backoff(void)
{
    struct adv_model m;
    setup(&m, ADV_ADAPT_FROZEN, -1);
    struct adv_verdict v;
    double pos = 60, ref = 60;
    for (int i = 0; i < 10; i++) { /* normal move up at 40 deg/s */
        pos += 4, ref += 4;
        struct adv_window w = win(pos, 40, 0);
        adv_step(&m, &w, &v);
    }
    int stall_at = -1, hold_at = -1, back_at = -1;
    double back_deg = 0;
    bool held = false;
    for (int i = 0; i < 40; i++) {
        double dps = held ? 0 : 40;
        if (!held)
            ref += 4; /* reference keeps going, the joint is stuck at pos */
        double extra = 15 + (held ? 25 : 2 * (ref - pos)); /* pushing harder as the error grows */
        struct adv_window w = { .pos_deg = pos, .ref_deg = ref, .ref_dps = dps,
                                .current_ma = true_current(pos, dps) + extra + NOISE_MA * gauss(), .armed = true };
        adv_step(&m, &w, &v);
        if ((v.alarm[ADV_STALL] || v.alarm[ADV_OBSTRUCTION]) && stall_at < 0)
            stall_at = i + 1;
        if (v.action == ADV_ACT_HOLD) {
            hold_at = i + 1;
            held = true;
            ref = pos + 1; /* loopd: setpoint := measured angle; the servo still presses */
        }
        if (v.action == ADV_ACT_BACKOFF) {
            back_at = i + 1;
            back_deg = v.backoff_deg;
        }
    }
    printf("stall driving up: alarm after %d windows, HOLD at %d, BACKOFF at %d (%+.1f deg)\n", stall_at, hold_at,
           back_at, back_deg);
    CHECK(stall_at > 0 && stall_at <= 5, "stall flagged after %d windows", stall_at);
    CHECK(hold_at == stall_at, "HOLD should be the first action");
    CHECK(back_at > hold_at, "no BACKOFF after the HOLD although the servo kept pushing");
    CHECK(back_deg < 0 && fabs(back_deg) <= ADV_BACKOFF_MAX_DEG, "BACKOFF %.1f deg not away from the push or too big",
          back_deg);
}

/* A slowly growing obstruction: +40 mA over 3 minutes during normal operation. */
static void test_slow_ramp(enum adv_adapt adapt, int minutes)
{
    struct adv_model m;
    setup(&m, adapt, -1);
    struct op o = { .pos = 90 };
    struct adv_verdict v;
    int ramp = minutes * 60 * WPS, at = -1, kind = -1;
    double extra_at = 0;
    for (int i = 0; i < ramp + 600 && at < 0; i++) {
        double extra = i < ramp ? 40.0 * i / ramp : 40.0;
        struct adv_window w = op_next(&o, extra);
        adv_step(&m, &w, &v);
        for (int k = 0; k < ADV_ALARMS && at < 0; k++)
            if (v.alarm[k]) {
                at = i;
                kind = k;
                extra_at = extra;
            }
    }
    printf("slow ramp (+40 mA over %d min), %s model: flagged as %s after %.1f s, at +%.1f mA\n", minutes,
           adapt == ADV_ADAPT_FROZEN ? "frozen" : "capped-adaptation", at >= 0 ? adv_alarm_name(kind) : "nothing",
           at / (double)WPS, extra_at);
    CHECK(at >= 0, "slow ramp never flagged");
    CHECK(extra_at <= 25.0, "flagged only at +%.1f mA", extra_at);
    if (adapt == ADV_ADAPT_CAPPED) {
        double worst = 0;
        for (int c = 0; c < ADV_CELLS; c++)
            worst = fabs(m.offset[c]) > worst ? fabs(m.offset[c]) : worst;
        printf("  largest learned offset %.1f mA (band: 15%% of expected, at least 10 mA)\n", worst);
        CHECK(worst <= 0.15 * 140 + 0.01, "learned beyond the band: %.1f mA", worst);
    }
}

/* One cell drifting slowly and steadily (holding at 90 deg, +30 mA over an
 * hour): capped adaptation follows it, so z stays low, until the learned change
 * reaches the band and DRIFT is raised instead of learning further. */
static void test_drift_band(void)
{
    struct adv_model m;
    setup(&m, ADV_ADAPT_CAPPED, -1);
    struct adv_verdict v;
    int ramp = 60 * 60 * WPS, at = -1, first = -1;
    double extra_at = 0;
    for (int i = 0; i < ramp && at < 0; i++) {
        double extra = 30.0 * i / ramp;
        struct adv_window w = win(90, 0, extra);
        adv_step(&m, &w, &v);
        if (first < 0)
            for (int k = 0; k < ADV_ALARMS; k++)
                if (v.alarm[k])
                    first = k;
        if (v.alarm[ADV_DRIFT]) {
            at = i;
            extra_at = extra;
        }
    }
    double band = 0.15 * 75.0; /* 15% of the expected 75 mA at 90 deg holding */
    printf("steady drift in one cell (+30 mA over 60 min), capped model: first alarm %s; DRIFT after %.0f s at +%.1f mA, "
           "learned offset %.2f mA (band %.2f mA), action %s\n",
           first >= 0 ? adv_alarm_name(first) : "none", at / (double)WPS, extra_at, m.offset[adv_cell(&(struct adv_window){ .pos_deg = 90 })],
           band, adv_action_name(v.action));
    CHECK(at >= 0, "DRIFT never raised");
    CHECK(first == ADV_DRIFT, "first alarm was %s, expected drift", first >= 0 ? adv_alarm_name(first) : "none");
    CHECK(m.offset[adv_cell(&(struct adv_window){ .pos_deg = 90 })] <= band + 0.01, "learned beyond the band");
    CHECK(extra_at <= band + 3, "DRIFT only at +%.1f mA", extra_at);
}

/* Cells with too few calibration windows use the global model and cannot raise
 * alarms from their own (tiny) variance. */
static void test_untrained_cells(void)
{
    struct adv_model m;
    struct adv_config c;
    adv_config_default(&c);
    struct adv_backend b;
    adv_stat_init(&stat, &b, c.min_n);
    adv_init(&m, &c, b, cal_store, sizeof(cal_store) / sizeof(cal_store[0]));
    /* 140-150 deg: where the global holding model is close to the truth, so
     * the test is about variance, not about a lucky bias */
    calibrate(&m, 14); /* no hold calibration at 140-150 deg ... */
    for (int k = 0; k < 5; k++) { /* ... except five noiseless windows */
        struct adv_window w = { .pos_deg = 145, .ref_deg = 145, .ref_dps = 0,
                                .current_ma = true_current(145, 0), .armed = true };
        adv_calibrate_add(&m, &w);
    }
    CHECK(adv_calibrate_finish(&m), "calibration failed");
    struct adv_verdict v;
    int alarms = 0, fallback = 0;
    for (int i = 0; i < 20; i++) {
        /* +12 mA: 4 sigma for the cell's own noise floor, ordinary for the global holding model */
        struct adv_window w = { .pos_deg = 145, .ref_deg = 145, .ref_dps = 0,
                                .current_ma = true_current(145, 0) + 12, .armed = true };
        adv_step(&m, &w, &v);
        alarms += v.alarm[ADV_OBSTRUCTION];
        fallback += v.cell_fallback;
    }
    printf("untrained cell (5 windows): fallback in %d/20 windows, global expected %.1f mA vs true %.1f, "
           "sigma used %.1f mA (own would be the %.0f mA floor), %d alarm-windows at +12 mA\n",
           fallback, v.expected_ma, true_current(145, 0), v.sigma_ma, c.sigma_floor_ma, alarms);
    CHECK(fabs(v.expected_ma - true_current(145, 0)) < 4, "test point is not where the global model is unbiased");
    CHECK(v.sigma_ma > 2 * c.sigma_floor_ma, "fallback did not use the global spread");
    CHECK(fallback == 20, "cell with 5 windows did not fall back");
    CHECK(alarms == 0, "alarm raised from a sparsely trained cell");
    /* a large deviation is still caught through the global model */
    int caught = 0;
    for (int i = 0; i < 10; i++) {
        struct adv_window w = { .pos_deg = 145, .ref_deg = 145, .ref_dps = 0,
                                .current_ma = true_current(145, 0) + 120, .armed = true };
        adv_step(&m, &w, &v);
        caught |= v.alarm[ADV_OBSTRUCTION];
    }
    CHECK(caught, "+120 mA in an untrained cell not caught by the global model");
}

static void test_power_lost(void)
{
    struct adv_model m;
    setup(&m, ADV_ADAPT_FROZEN, -1);
    struct adv_verdict v;
    int at = -1, actions = 0;
    for (int i = 0; i < 10; i++) {
        struct adv_window w = { .pos_deg = 90, .ref_deg = 90 + i, .ref_dps = 30, .current_ma = 3, .armed = true };
        adv_step(&m, &w, &v);
        if (v.alarm[ADV_POWER_LOST] && at < 0)
            at = i + 1;
        actions += v.action == ADV_ACT_BACKOFF;
    }
    /* the reference has arrived, the joint is still stuck 30 deg short: still power lost */
    int still = 0;
    for (int i = 0; i < 20; i++) {
        struct adv_window w = { .pos_deg = 90, .ref_deg = 120, .ref_dps = 0, .current_ma = 3, .armed = true };
        adv_step(&m, &w, &v);
        still += v.alarm[ADV_POWER_LOST];
        actions += v.action == ADV_ACT_BACKOFF;
    }
    /* holding where it should be with low current is not an alarm by itself */
    struct adv_model m2;
    setup(&m2, ADV_ADAPT_FROZEN, -1);
    int hold_alarm = 0;
    for (int i = 0; i < 20; i++) {
        struct adv_window w = { .pos_deg = 90, .ref_deg = 90.5, .ref_dps = 0, .current_ma = 3, .armed = true };
        adv_step(&m2, &w, &v);
        hold_alarm += v.alarm[ADV_POWER_LOST];
    }
    printf("power lost (3 mA while moving): flagged after %d windows, still raised %d/20 windows once the reference "
           "stopped 30 deg ahead, BACKOFF x%d\n", at, still, actions);
    CHECK(at > 0 && at <= 4, "power lost flagged after %d windows", at);
    CHECK(still == 20, "cleared while stuck short of the reference (%d/20)", still);
    CHECK(hold_alarm == 0, "power lost while holding in place");
    CHECK(actions == 0, "BACKOFF with no power");
}

static void test_disarmed(void)
{
    struct adv_model m;
    setup(&m, ADV_ADAPT_FROZEN, -1);
    struct adv_verdict v;
    int alarms = 0, actions = 0;
    for (int i = 0; i < 20; i++) {
        struct adv_window w = win(90, 0, 80);
        w.armed = false;
        adv_step(&m, &w, &v);
        for (int k = 0; k < ADV_ALARMS; k++)
            alarms += v.alarm[k];
        actions += v.action != ADV_ACT_NONE;
    }
    CHECK(alarms == 0 && actions == 0, "alarms or actions while the outputs are off");
}

/* A second backend plugs in without touching the detector. */
static double const_expect(void *ctx, const struct adv_window *w, bool global, bool *fb)
{
    (void)w;
    (void)global;
    *fb = false;
    return *(double *)ctx;
}
static bool const_fit(void *ctx, const struct adv_window *w, unsigned n)
{
    double s = 0;
    for (unsigned i = 0; i < n; i++)
        s += w[i].current_ma;
    *(double *)ctx = n ? s / n : 0;
    return n > 0;
}
static void test_backend_interface(void)
{
    static double mean_ma;
    struct adv_backend b = { .name = "constant", .ctx = &mean_ma, .fit = const_fit, .expect = const_expect };
    struct adv_config c;
    adv_config_default(&c);
    struct adv_model m;
    adv_init(&m, &c, b, cal_store, sizeof(cal_store) / sizeof(cal_store[0]));
    for (int i = 0; i < 300; i++) {
        struct adv_window w = win(90, 0, 0);
        adv_calibrate_add(&m, &w);
    }
    CHECK(adv_calibrate_finish(&m), "constant backend calibration failed");
    struct adv_verdict v;
    int at = -1;
    for (int i = 0; i < 10; i++) {
        struct adv_window w = win(90, 0, 40);
        adv_step(&m, &w, &v);
        if (v.alarm[ADV_OBSTRUCTION] && at < 0)
            at = i + 1;
    }
    printf("second backend (%s): obstruction flagged after %d windows\n", b.name, at);
    CHECK(at > 0 && at <= 5, "detector did not work with another backend");
}

static void test_accum(void)
{
    struct adv_accum a;
    adv_accum_reset(&a);
    for (int i = 0; i < 10; i++)
        adv_accum_add(&a, i * 0.01, 50 + i * 0.3, 50 + i * 0.3, 100 + i, true);
    struct adv_window w;
    CHECK(adv_accum_take(&a, &w), "window not produced");
    CHECK(fabs(w.ref_dps - 30.0) < 1e-9, "speed %.3f, expected 30", w.ref_dps);
    CHECK(fabs(w.current_ma - 104.5) < 1e-9, "mean current %.3f", w.current_ma);
    CHECK(w.armed, "armed lost");
    CHECK(!adv_accum_take(&a, &w), "window from no samples");
}

int main(void)
{
    test_accum();
    test_learns_curve();
    test_no_false_alarm();
    test_obstruction_step();
    test_stall_then_backoff();
    test_slow_ramp(ADV_ADAPT_FROZEN, 3);
    test_slow_ramp(ADV_ADAPT_CAPPED, 3);
    test_slow_ramp(ADV_ADAPT_FROZEN, 30);  /* slow enough for adaptation to follow ... */
    test_slow_ramp(ADV_ADAPT_CAPPED, 30);  /* ... so the band has to catch it */
    test_drift_band();
    test_untrained_cells();
    test_power_lost();
    test_disarmed();
    test_backend_interface();
    if (failures) {
        printf("test_advisor_model: %d FAILED\n", failures);
        return 1;
    }
    printf("test_advisor_model: all checks passed\n");
    return 0;
}
