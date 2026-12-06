/* The advisor's model and detector. See include/advisor_model.h. */
#include "advisor_model.h"

#include <math.h>
#include <string.h>

/* ---- windows ------------------------------------------------------------- */

void adv_accum_reset(struct adv_accum *a)
{
    memset(a, 0, sizeof(*a));
    a->armed_all = true;
}

void adv_accum_add(struct adv_accum *a, double t_s, double pos_deg, double ref_deg, double current_ma, bool armed)
{
    if (a->n == 0) {
        a->ref_first = ref_deg;
        a->t_first = t_s;
    }
    a->ref_last = ref_deg;
    a->t_last = t_s;
    a->pos += pos_deg;
    a->ref += ref_deg;
    a->cur += current_ma;
    a->armed_all = a->armed_all && armed;
    a->n++;
}

bool adv_accum_take(struct adv_accum *a, struct adv_window *w)
{
    if (a->n < 2 || a->t_last <= a->t_first) {
        adv_accum_reset(a);
        return false;
    }
    w->pos_deg = a->pos / a->n;
    w->ref_deg = a->ref / a->n;
    w->current_ma = a->cur / a->n;
    w->ref_dps = (a->ref_last - a->ref_first) / (a->t_last - a->t_first);
    w->armed = a->armed_all;
    adv_accum_reset(a);
    return true;
}

enum adv_motion adv_motion_of(double ref_dps)
{
    if (ref_dps > ADV_MOVING_DPS)
        return ADV_UP;
    if (ref_dps < -ADV_MOVING_DPS)
        return ADV_DOWN;
    return ADV_HOLD;
}

int adv_cell(const struct adv_window *w)
{
    int bin = (int)floor(w->pos_deg / (180.0 / ADV_BINS));
    if (bin < 0)
        bin = 0;
    if (bin >= ADV_BINS)
        bin = ADV_BINS - 1;
    return bin * ADV_MOTIONS + (int)adv_motion_of(w->ref_dps);
}

/* ---- statistical backend --------------------------------------------------- */

static void sums_add(struct adv_fit_sums *s, double x, double y)
{
    s->n += 1;
    s->sx += x;
    s->sy += y;
    s->sxx += x * x;
    s->sxy += x * y;
}

/* y = a + b x by least squares; the mean alone when x barely varies (holding,
 * or a single speed in the data), so an unidentifiable slope is never invented. */
static double sums_predict(const struct adv_fit_sums *s, double x)
{
    double mean_y = s->sy / s->n;
    double var_x = s->sxx / s->n - (s->sx / s->n) * (s->sx / s->n);
    if (s->n < 3 || var_x < 1.0) /* speed spread under 1 deg/s */
        return mean_y;
    double b = (s->sxy / s->n - (s->sx / s->n) * mean_y) / var_x;
    double a = mean_y - b * (s->sx / s->n);
    return a + b * x;
}

static bool stat_fit(void *ctx, const struct adv_window *w, unsigned n)
{
    struct adv_stat *s = ctx;
    memset(s->cell, 0, sizeof(s->cell));
    memset(s->global, 0, sizeof(s->global));
    unsigned used = 0;
    for (unsigned i = 0; i < n; i++) {
        if (!w[i].armed)
            continue;
        double x = fabs(w[i].ref_dps);
        sums_add(&s->cell[adv_cell(&w[i])], x, w[i].current_ma);
        sums_add(&s->global[adv_motion_of(w[i].ref_dps)], x, w[i].current_ma);
        used++;
    }
    return used > 0;
}

static double stat_expect(void *ctx, const struct adv_window *w, bool global, bool *fallback)
{
    struct adv_stat *s = ctx;
    const struct adv_fit_sums *c = &s->cell[adv_cell(w)];
    double x = fabs(w->ref_dps);
    if (!global && c->n >= s->min_n) {
        *fallback = false;
        return sums_predict(c, x);
    }
    *fallback = true;
    const struct adv_fit_sums *g = &s->global[adv_motion_of(w->ref_dps)];
    if (g->n >= 1)
        return sums_predict(g, x);
    /* no data at all for this motion type: pool everything */
    struct adv_fit_sums all = { 0 };
    for (int k = 0; k < ADV_MOTIONS; k++) {
        all.n += s->global[k].n;
        all.sx += s->global[k].sx;
        all.sy += s->global[k].sy;
        all.sxx += s->global[k].sxx;
        all.sxy += s->global[k].sxy;
    }
    return all.n >= 1 ? sums_predict(&all, x) : 0.0;
}

void adv_stat_init(struct adv_stat *s, struct adv_backend *b, unsigned min_n)
{
    memset(s, 0, sizeof(*s));
    s->min_n = min_n;
    b->name = "statistical (per-cell least squares)";
    b->ctx = s;
    b->fit = stat_fit;
    b->expect = stat_expect;
}

/* ---- detector ---------------------------------------------------------------- */

void adv_config_default(struct adv_config *c)
{
    c->min_n = 20;
    c->z_on = 4.0;
    c->z_off = 2.0;
    c->n_on = 3;
    c->n_off = 5;
    c->sigma_floor_ma = 3.0;
    c->stall_err_deg = 3.0;
    c->stall_grow_deg = 1.0;
    c->stall_span = 5;
    c->stall_z = 3.0;
    c->power_lost_ma = 15.0;
    c->adapt = ADV_ADAPT_FROZEN;
    c->adapt_rate = 0.02;
    c->adapt_band_frac = 0.15;
    c->adapt_band_min_ma = 10.0;
    c->backoff_deg = 3.0;
}

void adv_init(struct adv_model *m, const struct adv_config *cfg, struct adv_backend backend,
              struct adv_window *cal_storage, unsigned cal_cap)
{
    memset(m, 0, sizeof(*m));
    m->cfg = *cfg;
    if (m->cfg.backoff_deg > ADV_BACKOFF_MAX_DEG)
        m->cfg.backoff_deg = ADV_BACKOFF_MAX_DEG;
    if (m->cfg.stall_span >= sizeof(m->err_hist) / sizeof(m->err_hist[0]))
        m->cfg.stall_span = sizeof(m->err_hist) / sizeof(m->err_hist[0]) - 1;
    m->backend = backend;
    m->cal = cal_storage;
    m->cal_cap = cal_cap;
}

bool adv_calibrate_add(struct adv_model *m, const struct adv_window *w)
{
    if (m->cal_n >= m->cal_cap)
        return false;
    m->cal[m->cal_n++] = *w;
    return true;
}

static void resid_add(struct adv_resid *r, double x)
{
    r->n += 1;
    double d = x - r->mean;
    r->mean += d / r->n;
    r->m2 += d * (x - r->mean);
}

static double resid_sd(const struct adv_resid *r)
{
    return r->n >= 2 ? sqrt(r->m2 / (r->n - 1)) : 0.0;
}

bool adv_calibrate_finish(struct adv_model *m)
{
    if (!m->backend.fit(m->backend.ctx, m->cal, m->cal_n))
        return false;
    memset(m->cell, 0, sizeof(m->cell));
    memset(m->global, 0, sizeof(m->global));
    for (unsigned i = 0; i < m->cal_n; i++) {
        const struct adv_window *w = &m->cal[i];
        if (!w->armed)
            continue;
        bool fb;
        /* cell statistics: residuals of the cell's own prediction;
         * global statistics: residuals of the global prediction */
        double r = w->current_ma - m->backend.expect(m->backend.ctx, w, false, &fb);
        if (!fb)
            resid_add(&m->cell[adv_cell(w)], r);
        double rg = w->current_ma - m->backend.expect(m->backend.ctx, w, true, &fb);
        resid_add(&m->global[adv_motion_of(w->ref_dps)], rg);
    }
    memset(m->offset, 0, sizeof(m->offset));
    memset(m->alarm, 0, sizeof(m->alarm));
    m->err_n = 0;
    m->calibrated = true;
    return true;
}

/* Residual mean and spread: the cell's own once it has min_n calibration
 * windows, else those of the global prediction for the motion type. */
static void resid_stats(const struct adv_model *m, int cell, enum adv_motion mo, bool global, double *mean, double *sd)
{
    const struct adv_resid *r = global ? &m->global[mo] : &m->cell[cell];
    *mean = r->n >= 1 ? r->mean : 0.0;
    *sd = resid_sd(r);
    if (*sd < m->cfg.sigma_floor_ma)
        *sd = m->cfg.sigma_floor_ma;
}

/* Hysteresis: n_on consecutive windows to raise, n_off to clear. */
static void hyst(struct adv_hyst *h, bool raise, bool clear, unsigned n_on, unsigned n_off)
{
    if (!h->active) {
        h->on_count = raise ? h->on_count + 1 : 0;
        if (h->on_count >= n_on) {
            h->active = true;
            h->off_count = 0;
        }
    } else {
        h->off_count = clear ? h->off_count + 1 : 0;
        if (h->off_count >= n_off) {
            h->active = false;
            h->on_count = 0;
        }
    }
}

void adv_step(struct adv_model *m, const struct adv_window *w, struct adv_verdict *v)
{
    const struct adv_config *c = &m->cfg;
    memset(v, 0, sizeof(*v));
    v->cell = adv_cell(w);
    if (!m->calibrated || !w->armed) {
        /* outputs off (or nothing learned yet): nothing to judge, start fresh */
        memset(m->alarm, 0, sizeof(m->alarm));
        m->err_n = 0;
        m->hold_sent = m->backoff_sent = false;
        m->pushing_after_hold = 0;
        m->push_dir = 0;
        return;
    }
    enum adv_motion mo = adv_motion_of(w->ref_dps);
    /* one consistent choice per window: the cell's own prediction and
     * statistics, or the global prediction and its statistics */
    bool global;
    double base = m->backend.expect(m->backend.ctx, w, false, &global);
    if (!global && m->cell[v->cell].n < m->cfg.min_n) {
        global = true;
        base = m->backend.expect(m->backend.ctx, w, true, &global);
        global = true;
    }
    double mean, sd;
    resid_stats(m, v->cell, mo, global, &mean, &sd);
    double expected = base + mean + (c->adapt == ADV_ADAPT_CAPPED ? m->offset[v->cell] : 0.0);
    double r = w->current_ma - expected;
    v->expected_ma = expected;
    v->residual_ma = r;
    v->sigma_ma = sd;
    v->z = r / sd;
    v->cell_fallback = global;

    /* position error history for the stall rule */
    double err = fabs(w->ref_deg - w->pos_deg);
    unsigned cap = sizeof(m->err_hist) / sizeof(m->err_hist[0]);
    m->err_hist[m->err_n % cap] = err;
    m->err_n++;
    bool grown = false;
    if (m->err_n > c->stall_span) {
        double then = m->err_hist[(m->err_n - 1 - c->stall_span) % cap];
        grown = err - then >= c->stall_grow_deg;
    }

    bool obstruct = v->z > c->z_on;
    bool stall = err >= c->stall_err_deg && grown && v->z >= c->stall_z;
    /* no current while the joint should be working: moving, or far from
     * where it is told to be (a joint stuck short of its reference with no
     * current is not holding, it is unpowered) */
    bool should_work = mo != ADV_HOLD || err >= c->stall_err_deg;
    bool nopower = should_work && w->current_ma < c->power_lost_ma;
    bool drift = false;

    /* capped adaptation: learn slow change only while all is quiet, and only
     * inside the band; reaching the band is itself an alarm */
    if (c->adapt == ADV_ADAPT_CAPPED) {
        double band = fabs(base + mean) * c->adapt_band_frac;
        if (band < c->adapt_band_min_ma)
            band = c->adapt_band_min_ma;
        bool quiet = true;
        for (int k = 0; k < ADV_ALARMS; k++)
            quiet = quiet && !m->alarm[k].active;
        double *off = &m->offset[v->cell];
        if (quiet && fabs(v->z) < c->z_off) {
            *off += c->adapt_rate * r;
            if (*off > band)
                *off = band;
            if (*off < -band)
                *off = -band;
        }
        drift = fabs(*off) >= band * 0.999;
    }

    bool was_stall = m->alarm[ADV_STALL].active;
    hyst(&m->alarm[ADV_OBSTRUCTION], obstruct, v->z < c->z_off, c->n_on, c->n_off);
    hyst(&m->alarm[ADV_STALL], stall, err < c->stall_err_deg / 2 || v->z < c->z_off, c->n_on, c->n_off);
    hyst(&m->alarm[ADV_POWER_LOST], nopower, w->current_ma >= 2 * c->power_lost_ma || !should_work, c->n_on,
         c->n_off);
    hyst(&m->alarm[ADV_DRIFT], drift, !drift, c->n_on, c->n_off);
    for (int k = 0; k < ADV_ALARMS; k++)
        v->alarm[k] = m->alarm[k].active;

    if (!was_stall && m->alarm[ADV_STALL].active)
        m->push_dir = w->ref_deg >= w->pos_deg ? 1.0 : -1.0;

    bool trouble = v->alarm[ADV_OBSTRUCTION] || v->alarm[ADV_STALL] || v->alarm[ADV_DRIFT];
    if (!trouble) {
        /* episode over */
        m->hold_sent = m->backoff_sent = false;
        m->pushing_after_hold = 0;
        m->push_dir = 0;
        return;
    }
    if (!m->hold_sent) {
        v->action = ADV_ACT_HOLD;
        m->hold_sent = true;
        return;
    }
    /* BACKOFF only for a stall against something: it began while driving, the
     * HOLD has stopped the motion, and the current is still high at a standstill */
    if (m->push_dir != 0 && !m->backoff_sent && mo == ADV_HOLD && obstruct) {
        if (++m->pushing_after_hold >= c->n_on) {
            v->action = ADV_ACT_BACKOFF;
            v->backoff_deg = -m->push_dir * c->backoff_deg;
            m->backoff_sent = true;
        }
    } else if (!obstruct) {
        m->pushing_after_hold = 0;
    }
}

const char *adv_alarm_name(enum adv_alarm_kind k)
{
    static const char *const names[ADV_ALARMS] = { "obstruction", "stall", "power_lost", "drift" };
    return k < ADV_ALARMS ? names[k] : "?";
}

const char *adv_action_name(enum adv_action a)
{
    return a == ADV_ACT_HOLD ? "HOLD" : a == ADV_ACT_BACKOFF ? "BACKOFF" : "none";
}
