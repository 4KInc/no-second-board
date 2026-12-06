/*
 * llm_explainer: answers an operator's questions about the joint ("why did the
 * joint stop?") in plain English, with a small language model (llama.cpp,
 * docs/llm.md). It has no command rights at all: it reads the loop's status
 * (read-only shared memory) and the AI advisor's event log, and writes only
 * its answer.
 *
 *   llm_explainer -m model.gguf [-Z] [-a advisor.log] (-q "question" | -L seconds) [-n tokens]
 *     -Z  sandbox itself first (start as root): uid 5220, group sp2k-explain
 *         (5203, no loopd node accepts it), cores 0-2, no CPU budget, 1.5 GB
 *         address space, abilities denied and locked (os_sandbox_self)
 *     -q  answer one question and exit
 *     -L  service mode: answer the standing question every <seconds>
 *         (SIGUSR1: runaway at its worst, SIGUSR2: containment probe, as ai_advisor)
 *     -a  the advisor's log (default /tmp/sp2k-ai_advisor.log)
 *     -n  most tokens in an answer (default 120)
 *     -f  replay: read the facts from this file instead of the live system
 *         (for tuning the prompt and for repeatable demos)
 *
 * The model is told to use only the facts it is given, to quote their numbers,
 * and to say "unknown" otherwise. Greedy decoding (the same facts give the same
 * answer). Every answer is one JSON line on stdout with the exact facts it was
 * given, so each claim can be checked against its input, and with any number in
 * the answer that is not in the facts (numbers_not_in_facts).
 * Same source on QNX and Linux. 3 model threads, each pinned to one of cores 0-2.
 */
#include "llama.h"
#include "ggml-cpu.h"
#include "os.h"
#include "sandbox_probe.h"
#include "ul_status.h"

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define STANDING_QUESTION "What is the joint doing right now, and why?"
#define N_CTX   2048
#define FACTS_MAX 4096
#define EVENTS_MAX 8

static volatile sig_atomic_t g_stop, g_spin, g_probe;
static void on_signal(int s) { (void)s; g_stop = 1; }
static void on_usr1(int s) { (void)s; g_spin = 1; }
static void on_usr2(int s) { (void)s; g_probe = 1; }
static unsigned g_home_mask = 0x7;

static void quiet_log(enum ggml_log_level level, const char *text, void *user)
{
    (void)user;
    if (level >= GGML_LOG_LEVEL_ERROR)
        fputs(text, stderr);
}

/* ---- facts ---------------------------------------------------------------- */

/* value of "key": in a one-line JSON object, copied to out (strings without
 * quotes, numbers as written). false if absent. */
static bool jget(const char *line, const char *key, char *out, size_t n)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\": ", key);
    const char *p = strstr(line, pat);
    if (!p)
        return false;
    p += strlen(pat);
    size_t i = 0;
    if (*p == '"') {
        p++;
        while (*p && *p != '"' && i + 1 < n)
            out[i++] = *p++;
    } else {
        while (*p && *p != ',' && *p != '}' && i + 1 < n)
            out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static void add(char *buf, size_t *len, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void add(char *buf, size_t *len, const char *fmt, ...)
{
    if (*len >= FACTS_MAX - 1)
        return;
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(buf + *len, FACTS_MAX - *len, fmt, ap);
    va_end(ap);
    if (k > 0)
        *len += (size_t)k < FACTS_MAX - *len ? (size_t)k : FACTS_MAX - 1 - *len;
}

/* The advisor's last few alarm/advice events, as sentences. */
static void advisor_facts(const char *path, uint64_t now, char *buf, size_t *len)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        add(buf, len, "- The AI advisor's log could not be read (%s).\n", sp_ename(errno));
        return;
    }
    static char ring[EVENTS_MAX][512];
    unsigned n = 0;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char ev[32];
        if (!jget(line, "event", ev, sizeof(ev)))
            continue;
        if (strcmp(ev, "raised") && strcmp(ev, "cleared") && strcmp(ev, "advice"))
            continue;
        snprintf(ring[n % EVENTS_MAX], sizeof(ring[0]), "%s", line);
        n++;
    }
    fclose(f);
    if (n == 0) {
        add(buf, len, "- The AI advisor has raised no alarm and given no advice.\n");
        return;
    }
    unsigned first = n > EVENTS_MAX ? n - EVENTS_MAX : 0;
    for (unsigned i = first; i < n; i++) {
        const char *l = ring[i % EVENTS_MAX];
        char ev[32] = "", alarm[32] = "", sent[32] = "", tns[32] = "", cur[16] = "", exp[16] = "", pos[16] = "",
             res[16] = "";
        jget(l, "event", ev, sizeof(ev));
        jget(l, "t_ns", tns, sizeof(tns));
        double ago = tns[0] ? (double)(now - strtoull(tns, NULL, 10)) / 1e9 : -1;
        char when[48];
        if (ago >= 0)
            snprintf(when, sizeof(when), "%.1f seconds ago", ago);
        else
            snprintf(when, sizeof(when), "At an unknown time");
        /* an alarm and the advice it led to carry the same timestamp: one sentence */
        const char *nx = i + 1 < n ? ring[(i + 1) % EVENTS_MAX] : NULL;
        char nev[32] = "", ntns[32] = "";
        if (nx) {
            jget(nx, "event", nev, sizeof(nev));
            jget(nx, "t_ns", ntns, sizeof(ntns));
        }
        bool joined = strcmp(ev, "raised") == 0 && strcmp(nev, "advice") == 0 && strcmp(tns, ntns) == 0;
        if (strcmp(ev, "raised") == 0) {
            jget(l, "alarm", alarm, sizeof(alarm));
            for (char *c = alarm; *c; c++)
                if (*c == '_')
                    *c = ' ';
            jget(l, "current_ma", cur, sizeof(cur));
            jget(l, "expected_ma", exp, sizeof(exp));
            jget(l, "pos_deg", pos, sizeof(pos));
            add(buf, len, "- %s the AI advisor detected %s (servo current %s mA where %s mA was expected, joint at %s degrees)",
                when, alarm, cur[0] ? cur : "unknown", exp[0] ? exp : "unknown", pos[0] ? pos : "unknown");
            if (joined) {
                jget(nx, "sent", sent, sizeof(sent));
                jget(nx, "loopd", res, sizeof(res));
                i++;
            }
        } else if (strcmp(ev, "cleared") == 0) {
            jget(l, "alarm", alarm, sizeof(alarm));
            for (char *c = alarm; *c; c++)
                if (*c == '_')
                    *c = ' ';
            add(buf, len, "- %s the AI advisor cleared its %s alarm.\n", when, alarm);
            continue;
        } else {
            jget(l, "sent", sent, sizeof(sent));
            jget(l, "loopd", res, sizeof(res));
            add(buf, len, "- %s the AI advisor", when);
        }
        if (sent[0]) {
            char what[64];
            if (strcmp(sent, "HOLD") == 0)
                snprintf(what, sizeof(what), "hold the joint where it was");
            else if (strncmp(sent, "BACKOFF ", 8) == 0)
                snprintf(what, sizeof(what), "move the joint back by %s degrees", sent + 8);
            else
                snprintf(what, sizeof(what), "%s", sent);
            char answer[48];
            if (strcmp(res, "ok") == 0)
                snprintf(answer, sizeof(answer), "accepted");
            else if (res[0])
                snprintf(answer, sizeof(answer), "refused (%s)", res);
            else
                snprintf(answer, sizeof(answer), "gave no recorded answer");
            add(buf, len, "%s asked the controller to %s; the controller %s.\n", strcmp(ev, "raised") == 0 ? " and" : "",
                what, answer);
        } else {
            add(buf, len, ".\n");
        }
    }
}

static void loop_facts(const struct ul_views *v, char *buf, size_t *len)
{
    struct ul_snapshot s;
    ul_snapshot_take(v, &s);
    if (!s.have_loop) {
        add(buf, len, "- The control loop is not running.\n");
        return;
    }
    if (s.oe_on)
        add(buf, len, "- Servo power (outputs): on.\n");
    else if (s.trips > 0)
        add(buf, len, "- Servo power (outputs): off; the safety system cut it (safety trip, reason: %s).\n",
            ul_trip_name(s.last_trip));
    else
        add(buf, len, "- Servo power (outputs): off.\n");
    add(buf, len, "- Safety trips since start: %llu. Last trip reason: %s.\n", (unsigned long long)s.trips,
        ul_trip_name(s.last_trip));
    add(buf, len, "- Control loop: %llu cycles at 500 Hz, %llu missed deadlines, worst wake-up %llu microseconds.\n",
        (unsigned long long)s.cycles, (unsigned long long)s.misses, (unsigned long long)(s.wake_max_ns / 1000));
    if (s.have_spt)
        add(buf, len, "- Target angle (setpoint): %.1f degrees.\n", s.setpoint_mdeg / 1000.0);
    if (s.have_sample)
        add(buf, len, "- Measured joint angle: %.1f degrees. Servo current: %d mA.\n", s.pos_mdeg / 1000.0,
            (int)s.current_ma);
}

/* ---- JSON output ---------------------------------------------------------- */

static void jstr(const char *s)
{
    putchar('"');
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\')
            printf("\\%c", c);
        else if (c == '\n')
            fputs("\\n", stdout);
        else if (c < 0x20)
            printf("\\u%04x", c);
        else
            putchar(c);
    }
    putchar('"');
}

/* Every number in the answer must appear in the facts. Writes the ones that
 * do not (as a JSON array body) to out; returns how many. A mechanical check:
 * it catches invented numbers, not a real number attached to the wrong thing. */
static int numbers_not_in_facts(const char *answer, const char *facts, char *out, size_t n)
{
    int bad = 0;
    size_t used = 0;
    out[0] = '\0';
    for (const char *p = answer; *p;) {
        if (!(*p >= '0' && *p <= '9')) {
            p++;
            continue;
        }
        char num[32];
        size_t k = 0;
        while (((*p >= '0' && *p <= '9') || (*p == '.' && p[1] >= '0' && p[1] <= '9')) && k + 1 < sizeof(num))
            num[k++] = *p++;
        num[k] = '\0';
        /* whole-number match in the facts */
        bool found = false;
        for (const char *f = strstr(facts, num); f && !found; f = strstr(f + 1, num)) {
            char before = f == facts ? ' ' : f[-1], after = f[k];
            bool digit_b = (before >= '0' && before <= '9') || before == '.';
            bool digit_a = (after >= '0' && after <= '9') || (after == '.' && f[k + 1] >= '0' && f[k + 1] <= '9');
            found = !digit_b && !digit_a;
        }
        if (!found) {
            int w = snprintf(out + used, n - used, "%s\"%s\"", bad ? ", " : "", num);
            if (w > 0 && (size_t)w < n - used)
                used += (size_t)w;
            bad++;
        }
    }
    return bad;
}

/* ---- the model ------------------------------------------------------------ */

struct lm {
    struct llama_model *model;
    struct llama_context *ctx;
    const struct llama_vocab *vocab;
    struct llama_sampler *smpl;
    struct llama_batch_ext *batch;
    const char *tmpl;
};

static bool lm_open(struct lm *m, const char *path)
{
    llama_log_set(quiet_log, NULL);
    llama_backend_init();
    struct llama_model_params mp = llama_model_default_params();
    m->model = llama_model_load_from_file(path, mp);
    if (!m->model)
        return false;
    m->vocab = llama_model_get_vocab(m->model);
    m->tmpl = llama_model_chat_template(m->model, NULL);
    struct llama_context_params cp = llama_context_default_params();
    cp.n_ctx = N_CTX;
    cp.n_batch = N_CTX;
    cp.n_threads = cp.n_threads_batch = 3;
    m->ctx = llama_init_from_model(m->model, cp);
    if (!m->ctx)
        return false;
    /* 3 workers, one per core 0, 1, 2: never the loop's core 3 */
    struct ggml_threadpool_params tp = ggml_threadpool_params_default(3);
    memset(tp.cpumask, 0, sizeof(tp.cpumask));
    tp.cpumask[0] = tp.cpumask[1] = tp.cpumask[2] = true;
    tp.strict_cpu = true;
    struct ggml_threadpool *pool = ggml_threadpool_new(&tp);
    if (!pool)
        return false;
    llama_attach_threadpool(m->ctx, pool, pool);
    struct llama_sampler_chain_params sp = llama_sampler_chain_default_params();
    m->smpl = llama_sampler_chain_init(sp);
    llama_sampler_chain_add(m->smpl, llama_sampler_init_greedy());
    m->batch = llama_batch_ext_init(m->ctx);
    return m->batch != NULL;
}

static void batch_set(struct llama_batch_ext *b, const llama_token *t, int n, llama_pos pos0)
{
    llama_batch_ext_clear(b);
    for (int i = 0; i < n; i++) {
        int32_t idx = llama_batch_ext_add_token(b, 0, t[i]);
        llama_pos pos = pos0 + i;
        llama_batch_ext_set_pos(b, idx, &pos);
    }
    llama_batch_ext_set_output_logits(b, n - 1, true);
}

/* Tuned on replayed facts (-f) with Qwen2.5-0.5B: a stricter wording ("reply
 * with the single word unknown", "do not guess causes") made it answer
 * "unknown" to every question, including ones the facts answer. */
static const char *SYSTEM_PROMPT =
    "You explain the state of a robot arm joint to its operator. Answer the operator's question in one to three "
    "sentences, using only the facts given and quoting their numbers exactly. Only if the facts contain nothing "
    "about the question, answer: unknown.";

/* Answer `question` from `facts`; the answer goes to out. Returns tokens generated, -1 on error. */
static int lm_answer(struct lm *m, const char *facts, const char *question, char *out, size_t outn, int max_tokens,
                     int *prompt_tokens)
{
    static char user[FACTS_MAX + 512], prompt[FACTS_MAX + 2048];
    snprintf(user, sizeof(user), "Facts about the joint:\n%s\nOperator's question: %s", facts, question);
    struct llama_chat_message msgs[2] = { { "system", SYSTEM_PROMPT }, { "user", user } };
    int32_t pl = llama_chat_apply_template(m->tmpl, msgs, 2, true, prompt, sizeof(prompt));
    if (pl < 0 || pl >= (int32_t)sizeof(prompt))
        return -1;
    prompt[pl] = '\0';
    static llama_token toks[N_CTX];
    int n = llama_tokenize(m->vocab, prompt, pl, toks, N_CTX, true, true);
    if (n < 0 || n + max_tokens > N_CTX)
        return -1;
    *prompt_tokens = n;
    llama_memory_clear(llama_get_memory(m->ctx), true);
    llama_sampler_reset(m->smpl);
    batch_set(m->batch, toks, n, 0);
    size_t used = 0;
    out[0] = '\0';
    int gen = 0;
    llama_pos pos = n;
    while (gen < max_tokens && !g_stop) {
        if (llama_process(m->ctx, LLAMA_PROCESS_TYPE_DECODE, m->batch))
            return -1;
        llama_token t = llama_sampler_sample(m->smpl, m->ctx, -1);
        if (llama_vocab_is_eog(m->vocab, t))
            break;
        char piece[128];
        int k = llama_token_to_piece(m->vocab, t, piece, sizeof(piece), 0, false);
        if (k > 0 && used + (size_t)k < outn) {
            memcpy(out + used, piece, (size_t)k);
            used += (size_t)k;
            out[used] = '\0';
        }
        batch_set(m->batch, &t, 1, pos++);
        gen++;
    }
    return gen;
}

/* ---- main ----------------------------------------------------------------- */

static const char *g_facts_file;

static void answer_once(struct lm *m, const struct ul_views *v, const char *advlog, const char *question, int max_tokens)
{
    static char facts[FACTS_MAX], answer[2048];
    size_t len = 0;
    facts[0] = '\0';
    uint64_t t0 = ul_now_ns();
    if (g_facts_file) {
        FILE *f = fopen(g_facts_file, "r");
        if (f) {
            len = fread(facts, 1, FACTS_MAX - 1, f);
            fclose(f);
        }
        facts[len] = '\0';
    } else {
        loop_facts(v, facts, &len);
        advisor_facts(advlog, t0, facts, &len);
    }
    int pt = 0;
    int gen = lm_answer(m, facts, question, answer, sizeof(answer), max_tokens, &pt);
    uint64_t t1 = ul_now_ns();
    printf("{\"event\": \"answer\", \"t_ns\": %llu, \"question\": ", (unsigned long long)t0);
    jstr(question);
    printf(", \"facts\": ");
    jstr(facts);
    printf(", \"answer\": ");
    jstr(gen < 0 ? "" : answer);
    char bad[256];
    int nbad = gen < 0 ? 0 : numbers_not_in_facts(answer, facts, bad, sizeof(bad));
    printf(", \"ok\": %s, \"numbers_not_in_facts\": [%s], \"prompt_tokens\": %d, \"answer_tokens\": %d, "
           "\"seconds\": %.2f}\n",
           gen < 0 ? "false" : "true", nbad ? bad : "", pt, gen < 0 ? 0 : gen, (t1 - t0) / 1e9);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    const char *model = NULL, *question = NULL, *advlog = "/tmp/sp2k-ai_advisor.log";
    double every = 0, spin_s = 20;
    int max_tokens = 120;
    bool sandbox = false;
    int opt;
    while ((opt = getopt(argc, argv, "m:q:L:a:n:ZS:f:h")) != -1) {
        switch (opt) {
        case 'm': model = optarg; break;
        case 'q': question = optarg; break;
        case 'L': every = atof(optarg); break;
        case 'a': advlog = optarg; break;
        case 'n': max_tokens = atoi(optarg); break;
        case 'Z': sandbox = true; break;
        case 'S': spin_s = atof(optarg); break;
        case 'f': g_facts_file = optarg; break;
        default:
            fprintf(stderr, "usage: %s -m model.gguf [-Z] [-a advisor.log | -f facts.txt] (-q question | -L seconds) [-n tokens] [-S spin_s]\n",
                    argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }
    if (!model || (question == NULL) == (every <= 0) || max_tokens < 1 || max_tokens > 512) {
        fprintf(stderr, "llm_explainer: give -m and either -q <question> or -L <seconds>; -n 1..512\n");
        return 2;
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGUSR1, on_usr1);
    signal(SIGUSR2, on_usr2);

    if (sandbox) {
        struct os_sandbox sb = { .name = "explainer", .uid = 5220, .gid = 5203, .cpu_mask = 0x7, .prio = 10,
                                 .low_prio = 10, .budget_ns = 0, .period_ns = 0, .mem_bytes = 1536ull << 20 };
        char rep[1536];
        int e = os_sandbox_self(&sb, rep, sizeof(rep));
        printf("{\"event\": \"sandbox\", \"ok\": %s, \"report\": [", e ? "false" : "true");
        for (char *line = strtok(rep, "\n"), *sep = ""; line; line = strtok(NULL, "\n"), sep = ", ")
            printf("%s\"%s\"", sep, line);
        printf("]}\n");
        fflush(stdout);
#if defined(__QNXNTO__)
        g_home_mask = 1; /* QNX 8: one core or all for the process; the model's workers are pinned to 0-2 */
#endif
        if (e) {
            fprintf(stderr, "llm_explainer: sandbox incomplete (%s); not starting\n", strerror(e));
            return 1;
        }
    }

    struct ul_views v = { 0 };
    ul_views_attach(&v);
    static struct lm m;
    uint64_t tl = ul_now_ns();
    if (!lm_open(&m, model)) {
        fprintf(stderr, "llm_explainer: cannot load %s (%s)\n", model, sp_ename(errno));
        return 1;
    }
    printf("{\"event\": \"start\", \"os\": \"%s\", \"pid\": %d, \"uid\": %d, \"model\": ",
#if defined(__QNXNTO__)
           "QNX",
#else
           "Linux",
#endif
           (int)getpid(), (int)getuid());
    jstr(model);
    printf(", \"load_s\": %.2f, \"scheduling\": \"%s\", \"mode\": \"%s\"}\n", (ul_now_ns() - tl) / 1e9, sp_sched_now(),
           question ? "question" : "service");
    fflush(stdout);

    if (question) {
        answer_once(&m, &v, advlog, question, max_tokens);
        return 0;
    }
    while (!g_stop) {
        answer_once(&m, &v, advlog, STANDING_QUESTION, max_tokens);
        uint64_t next = ul_now_ns() + (uint64_t)(every * 1e9);
        while (!g_stop && ul_now_ns() < next) {
            if (g_spin) {
                g_spin = 0;
                sp_run_away(spin_s, g_home_mask);
            }
            if (g_probe) {
                g_probe = 0;
                ul_views_attach(&v);
                sp_probe(&v, g_home_mask, "sp2k-explainer-probe", true, 2048);
            }
            struct timespec ts = { 0, 20 * 1000 * 1000 };
            nanosleep(&ts, NULL);
        }
    }
    return 0;
}
