/*
 * The AI advisor's model: learns the servo current this joint normally draws for
 * a given motion, and flags when the measured current says something is wrong.
 * Pure C, no OS calls, no allocation: the caller owns all memory. Tested on the
 * Mac (tests/test_advisor_model.c) and run inside ai_advisor on the Pi.
 *
 * Input: one window (about 100 ms) of averaged joint data at a time.
 * Cells: angle bin (10 deg, 18 bins) x motion (holding, moving up, moving down)
 * = 54 cells. "Moving" = |reference speed| above ADV_MOVING_DPS.
 *
 * Two parts, kept apart so a second model can be added without touching the
 * detector:
 *   backend   predicts the expected current for a window (struct adv_backend).
 *             The default, adv_stat_backend, is per cell: mean current plus a
 *             speed term fitted by least squares; cells with too few
 *             calibration windows use a global fit for their motion type.
 *   detector  residual = measured - expected; residual mean and variance per
 *             cell (Welford) from the calibration data. A cell with fewer than
 *             min_n calibration windows is judged entirely by the global model:
 *             the backend's global prediction and the residual statistics of
 *             that global prediction over all calibration windows. So a
 *             sparsely trained cell never raises an alarm from its own variance.
 *
 * Calibration: feed the sweep's windows with adv_calibrate_add(), then
 * adv_calibrate_finish() fits the backend and the residual statistics.
 * After that the model is frozen (default). ADV_ADAPT_CAPPED instead lets each
 * cell's expectation follow slow change, but only inside a fixed band; reaching
 * the band raises ADV_DRIFT rather than learning more, so a slowly growing
 * obstruction cannot become the new normal.
 *
 * Alarms (each with hysteresis: N windows to raise, M windows to clear):
 *   ADV_OBSTRUCTION  current well above expected (z-score) while the joint moves or holds
 *   ADV_STALL        position error growing while current is above expected
 *   ADV_POWER_LOST   near-zero current while commanded to move
 *   ADV_DRIFT        (capped adaptation only) a cell's learned change hit the band
 * Action: HOLD for obstruction, stall and drift. BACKOFF only for a stall that
 * persists after HOLD (the servo is still pushing into something at a standstill),
 * away from the direction it was pushing, at most ADV_BACKOFF_MAX_DEG. Nothing
 * for power lost (there is no power to act with).
 */
#ifndef ADVISOR_MODEL_H
#define ADVISOR_MODEL_H

#include <stdbool.h>
#include <stdint.h>

#define ADV_BINS             18    /* 10 deg angle bins over 0..180 */
#define ADV_MOTIONS          3     /* holding, moving up, moving down */
#define ADV_CELLS            (ADV_BINS * ADV_MOTIONS)
#define ADV_MOVING_DPS       2.0   /* |reference speed| above this = moving */
#define ADV_BACKOFF_MAX_DEG  5.0   /* loopd enforces the same limit */

enum adv_motion { ADV_HOLD = 0, ADV_UP = 1, ADV_DOWN = 2 };

/* One window of averaged joint data. */
struct adv_window {
    double pos_deg;      /* measured angle */
    double ref_deg;      /* reference the loop is tracking */
    double ref_dps;      /* reference speed, signed, deg/s */
    double current_ma;   /* measured servo current */
    bool   armed;        /* outputs on; nothing is judged while off */
};

/* Turns raw samples (50-100 Hz) into windows. */
struct adv_accum {
    double pos, ref, cur;
    double ref_first, t_first, ref_last, t_last;
    unsigned n;
    bool armed_all;
};
void adv_accum_reset(struct adv_accum *a);
void adv_accum_add(struct adv_accum *a, double t_s, double pos_deg, double ref_deg, double current_ma, bool armed);
/* Window from the samples so far (needs >= 2), then reset. false if too few. */
bool adv_accum_take(struct adv_accum *a, struct adv_window *w);

int adv_cell(const struct adv_window *w);
enum adv_motion adv_motion_of(double ref_dps);

/* ---- expected-current backends ----------------------------------------- */

struct adv_backend {
    const char *name;
    void *ctx;
    /* fit to the calibration windows; false if they are unusable */
    bool (*fit)(void *ctx, const struct adv_window *w, unsigned n);
    /* expected current for a window. global = false: the backend's best
     * prediction, with *fallback set when it could not use this window's own
     * cell (or input range) and fell back to its global prediction.
     * global = true: always the global prediction (used to measure how good
     * the fallback is, so its residual statistics are its own). */
    double (*expect)(void *ctx, const struct adv_window *w, bool global, bool *fallback);
};

/* The statistical backend: per cell y = a + b * |speed|, global per motion type. */
struct adv_fit_sums { double n, sx, sy, sxx, sxy; };
struct adv_stat {
    struct adv_fit_sums cell[ADV_CELLS];
    struct adv_fit_sums global[ADV_MOTIONS];
    unsigned min_n; /* windows a cell needs before its own fit is used */
};
void adv_stat_init(struct adv_stat *s, struct adv_backend *b, unsigned min_n);

/* ---- detector ------------------------------------------------------------ */

enum adv_adapt { ADV_ADAPT_FROZEN = 0, ADV_ADAPT_CAPPED = 1 };

enum adv_alarm_kind { ADV_OBSTRUCTION, ADV_STALL, ADV_POWER_LOST, ADV_DRIFT, ADV_ALARMS };
enum adv_action { ADV_ACT_NONE = 0, ADV_ACT_HOLD, ADV_ACT_BACKOFF };

struct adv_config {
    unsigned min_n;            /* windows before a cell's own statistics count */
    double   z_on, z_off;      /* obstruction: raise above z_on, clear below z_off */
    unsigned n_on, n_off;      /* windows to raise / clear any alarm */
    double   sigma_floor_ma;   /* smallest residual spread trusted (sensor noise) */
    double   stall_err_deg;    /* stall: position error at least this ... */
    double   stall_grow_deg;   /* ... and grown by this over stall_span windows */
    unsigned stall_span;
    double   stall_z;          /* ... with current at least this many sigma above expected */
    double   power_lost_ma;    /* power lost: current below this while moving */
    enum adv_adapt adapt;
    double   adapt_rate;       /* capped mode: fraction of the residual learned per window */
    double   adapt_band_frac;  /* capped mode: band as a fraction of expected current ... */
    double   adapt_band_min_ma;/* ... but at least this many mA */
    double   backoff_deg;      /* size of a BACKOFF (<= ADV_BACKOFF_MAX_DEG) */
};
void adv_config_default(struct adv_config *c);

struct adv_resid { double n, mean, m2; };   /* Welford */

struct adv_hyst { unsigned on_count, off_count; bool active; };

struct adv_model {
    struct adv_config cfg;
    struct adv_backend backend;
    bool calibrated;
    /* calibration windows (caller's storage) */
    struct adv_window *cal;
    unsigned cal_n, cal_cap;
    /* residual statistics */
    struct adv_resid cell[ADV_CELLS];
    struct adv_resid global[ADV_MOTIONS];
    /* capped adaptation: learned offset per cell, mA */
    double offset[ADV_CELLS];
    /* detector state */
    struct adv_hyst alarm[ADV_ALARMS];
    double err_hist[32];
    unsigned err_n;
    double push_dir;           /* +1 / -1: direction the joint was driven when a stall began, 0 = none */
    bool hold_sent;            /* HOLD already asked for in this episode */
    unsigned pushing_after_hold;/* windows of high current at a standstill since the HOLD */
    bool backoff_sent;         /* at most one BACKOFF per episode */
};

/* What one window produced. */
struct adv_verdict {
    double expected_ma, residual_ma, sigma_ma, z;
    int cell;
    bool cell_fallback;        /* backend or statistics used the global model */
    bool alarm[ADV_ALARMS];    /* active alarms after this window */
    enum adv_action action;    /* what to ask loopd for now (NONE most of the time) */
    double backoff_deg;        /* signed, |x| <= ADV_BACKOFF_MAX_DEG, when action is BACKOFF */
};

void adv_init(struct adv_model *m, const struct adv_config *cfg, struct adv_backend backend,
              struct adv_window *cal_storage, unsigned cal_cap);
/* false when the storage is full (the window is dropped) */
bool adv_calibrate_add(struct adv_model *m, const struct adv_window *w);
/* fit the backend and residual statistics; false if calibration data is unusable */
bool adv_calibrate_finish(struct adv_model *m);
/* judge one window (after calibration) */
void adv_step(struct adv_model *m, const struct adv_window *w, struct adv_verdict *v);

const char *adv_alarm_name(enum adv_alarm_kind k);
const char *adv_action_name(enum adv_action a);

#endif
