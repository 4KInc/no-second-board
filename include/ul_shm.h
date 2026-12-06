/*
 * Shared-memory contract between the processes of Unbreakable Loop.
 *
 * One region, "/unbreakable_loop". Every field has exactly one writer:
 *   sample        jointd        (position + current from the ADC / current sensor)
 *   command       control_loop  (servo target angle)
 *   setpoint      loopd         (operator / dashboard)
 *   advice_limit  loopd         (on behalf of ai_advisor)
 *   safe_request  control_loop
 *   oe_safe       watchdog      (1 = PCA9685 outputs disabled)
 *   stats         control_loop
 *
 * The loop never blocks on this region: readers use a bounded seqlock read
 * and treat a torn read as "no new data this cycle".
 */
#ifndef UL_SHM_H
#define UL_SHM_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#define UL_SHM_NAME        "/unbreakable_loop"
#define UL_SHM_MAGIC       0x554c4f4fu /* "ULOO" */
#define UL_SHM_VERSION     1u

#define UL_PERIOD_NS       2000000ull            /* 500 Hz */
#define UL_STALE_NS        (2ull * UL_PERIOD_NS) /* newest sample older than 2 cycles */
#define UL_SAFE_AFTER      25u                   /* consecutive stale cycles -> safe (50 ms) */
#define UL_RECOVER_AFTER   10u                   /* consecutive fresh cycles -> leave safe */

#define UL_HIST_US         1000u                 /* 1 us buckets 0..999 us, then overflow */

#define UL_SERVO_MIN_MDEG  0
#define UL_SERVO_MAX_MDEG  180000

/* Pulse codes on the watchdog channel. */
#define UL_PULSE_HEARTBEAT 0x10

/* GPIO lines (BCM numbering) on the 40-pin header. See docs/wiring.md. */
#define UL_GPIO_OE         17 /* header pin 11, PCA9685 OE (active low, pulled up) */
#define UL_GPIO_TIMING     22 /* header pin 15, high while the loop works */
#define UL_GPIO_MARKER     27 /* header pin 13, toggled by fault_injector at each fault */

struct ul_sample {
    int32_t  pos_mdeg;    /* measured joint angle, millidegrees */
    int32_t  current_ma;  /* servo supply current */
    uint64_t t_ns;        /* CLOCK_MONOTONIC time the sample was taken */
    uint32_t n;           /* jointd's running sample count */
};

struct ul_command {
    int32_t  target_mdeg; /* servo target angle */
    uint64_t t_ns;
    uint32_t n;
};

struct ul_seq_sample {
    _Atomic uint32_t seq; /* odd while being written */
    struct ul_sample v;
};

struct ul_seq_command {
    _Atomic uint32_t seq;
    struct ul_command v;
};

struct ul_stats {
    _Atomic uint64_t cycles;       /* cycles run */
    _Atomic uint64_t misses;       /* ticks skipped + cycles that overran the next tick */
    _Atomic uint64_t degraded;     /* cycles run on time with stale input */
    _Atomic uint64_t safe_entries; /* times the loop requested safe state */
    _Atomic uint64_t wake_max_ns;  /* worst wake-up latency after the tick */
    _Atomic uint64_t work_max_ns;  /* worst work time inside a cycle */
    _Atomic uint64_t hb_fail;      /* heartbeat pulses that could not be sent */
    _Atomic uint64_t started_ns;
    _Atomic uint32_t hist_wake_us[UL_HIST_US + 1];
};

struct ul_shm {
    _Atomic uint32_t magic;
    uint32_t version;

    struct ul_seq_sample  sample;
    struct ul_seq_command command;

    _Atomic int32_t  setpoint_mdeg;
    _Atomic int32_t  advice_limit_mdeg; /* max allowed |target - neutral|, or INT32_MAX */
    _Atomic uint32_t safe_request;
    _Atomic uint32_t oe_safe;

    _Atomic int32_t  pid_loop;
    _Atomic int32_t  pid_watchdog;
    _Atomic int32_t  pid_jointd;
    _Atomic int32_t  pid_ai;

    struct ul_stats stats;
};

/* Open (and on first use create and initialise) the region. Returns NULL on error. */
struct ul_shm *ul_shm_open(bool create);

/* Seqlock writer/reader. Readers try at most `tries` times; false = no consistent copy. */
void ul_sample_write(struct ul_seq_sample *box, const struct ul_sample *v);
bool ul_sample_read(struct ul_seq_sample *box, struct ul_sample *out, unsigned tries);
void ul_command_write(struct ul_seq_command *box, const struct ul_command *v);
bool ul_command_read(struct ul_seq_command *box, struct ul_command *out, unsigned tries);

uint64_t ul_now_ns(void);

#endif
