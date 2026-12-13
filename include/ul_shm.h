/*
 * Shared-memory contract between the processes of No Second Board.
 *
 * Four objects, each with exactly one writer. Every other process maps it
 * read-only (PROT_READ), so the OS, not the code, enforces who may write:
 *
 *   /sp2k_samples     jointd        joint angle + servo current (seqlocked), angle_implausible
 *   /sp2k_commands    control_loop  servo target (seqlocked), safe request, stats
 *   /sp2k_supervisor  watchdog      OE state, trips, arms
 *   /sp2k_setpoint    loopd         operator setpoint (already clamped by loopd)
 *
 * The loop never blocks on any of them: readers use a bounded seqlock read and
 * treat a torn or interrupted write as "no new data this cycle".
 */
#ifndef UL_SHM_H
#define UL_SHM_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#define UL_SHM_SAMPLES     "/sp2k_samples"
#define UL_SHM_COMMANDS    "/sp2k_commands"
#define UL_SHM_SUPERVISOR  "/sp2k_supervisor"
#define UL_SHM_SETPOINT    "/sp2k_setpoint"
#define UL_SHM_MAGIC       0x53503254u /* "SP2T" */
#define UL_SHM_VERSION     3u

#define UL_PERIOD_NS       2000000ull            /* 500 Hz */
#define UL_SAMPLE_PERIOD_NS 1162791ull           /* jointd: ADS1115 continuous mode at 860 SPS */
#define UL_STALE_NS        (2ull * UL_PERIOD_NS) /* newest sample older than 2 cycles */
#define UL_SAFE_AFTER      25u                   /* consecutive stale cycles -> safe request (50 ms) */
#define UL_RECOVER_AFTER   10u                   /* consecutive fresh cycles -> request released */
#define UL_RAMP_MDEG       120                   /* reference rate limit: 120 mdeg/cycle = 60 deg/s */

#define UL_HIST_US         1000u                 /* 1 us buckets 0..999 us, then overflow */

#define UL_SERVO_MIN_MDEG  0
#define UL_SERVO_MAX_MDEG  180000
#define UL_SETPOINT_DEFAULT 90000

/* Event codes on the watchdog's channel (os.h events; a pulse on QNX, a datagram on Linux). */
#define UL_WATCHDOG_NAME   "ul_watchdog"
#define UL_PULSE_HEARTBEAT 0x10 /* control_loop, every cycle */
#define UL_PULSE_ARM       0x11 /* loopd, on a write to /dev/loop/arm */

/* GPIO lines (BCM numbering) on the 40-pin header. See docs/wiring.md. */
#define UL_GPIO_OE         17 /* header pin 11, PCA9685 OE (active low, pulled up) */
#define UL_GPIO_TIMING     22 /* header pin 15, high while the loop works */
#define UL_GPIO_MARKER     27 /* header pin 13, toggled by fault_injector at each fault */

#define UL_CURRENT_UNKNOWN INT32_MIN

struct ul_sample {
    int32_t  pos_mdeg;    /* measured joint angle, millidegrees */
    int32_t  current_ma;  /* servo supply current, UL_CURRENT_UNKNOWN if not measured */
    uint64_t t_ns;        /* CLOCK_MONOTONIC time the sample was taken */
    uint32_t n;           /* jointd's running sample count */
};

struct ul_command {
    int32_t  target_mdeg; /* servo target angle */
    uint64_t t_ns;
    uint32_t n;
};

struct ul_seq_sample {
    _Atomic uint32_t seq; /* odd while being written; 0 = never written */
    struct ul_sample v;
};

struct ul_seq_command {
    _Atomic uint32_t seq;
    struct ul_command v;
};

struct ul_hdr {
    _Atomic uint32_t magic;
    uint32_t version;
    _Atomic int32_t pid; /* the writer's pid, 0 when it exited cleanly */
};

/* /sp2k_samples, written by jointd */
struct ul_samples_shm {
    struct ul_hdr hdr;
    struct ul_seq_sample sample;
    /* 1 while the angle readings are implausible (angle_check.h): set after
     * ANGLE_TRIP_AFTER in a row, cleared by a plausible one. The loop then
     * requests the safe state with reason UL_SAFE_ANGLE. */
    _Atomic uint32_t angle_implausible;
    _Atomic uint64_t implausible_samples; /* readings rejected (not published) */
    _Atomic uint64_t implausible_trips;   /* times angle_implausible was raised */
    _Atomic uint64_t implausible_trip_ns; /* when it was last raised */
};

struct ul_stats {
    _Atomic uint64_t cycles;        /* cycles run */
    _Atomic uint64_t misses;        /* ticks skipped + cycles that overran the next tick */
    _Atomic uint64_t degraded;      /* cycles run on time with stale input */
    _Atomic uint64_t safe_requests; /* times the loop asked for the safe state */
    _Atomic uint64_t wake_max_ns;   /* worst wake-up latency after the tick */
    _Atomic uint64_t work_max_ns;   /* worst work time inside a cycle */
    _Atomic uint64_t hb_fail;       /* heartbeat pulses that could not be sent */
    _Atomic uint64_t started_ns;
    _Atomic uint32_t hist_wake_us[UL_HIST_US + 1];
};

/* /sp2k_commands, written by control_loop */
struct ul_commands_shm {
    struct ul_hdr hdr;
    struct ul_seq_command command;
    _Atomic uint32_t safe_request; /* 1 = loop asks the watchdog for the safe state */
    _Atomic uint32_t safe_reason;  /* enum ul_safe, written before safe_request */
    _Atomic int32_t  ref_mdeg;     /* rate-limited reference the loop is tracking */
    struct ul_stats stats;
};

/* Why the loop requests the safe state. */
enum ul_safe { UL_SAFE_NONE = 0, UL_SAFE_STALE, UL_SAFE_ANGLE };

enum ul_trip { UL_TRIP_NONE = 0, UL_TRIP_BOOT, UL_TRIP_HEARTBEAT, UL_TRIP_LOOP_REQUEST, UL_TRIP_ANGLE_IMPLAUSIBLE };

/* /sp2k_supervisor, written by watchdog */
struct ul_supervisor_shm {
    struct ul_hdr hdr;
    _Atomic uint32_t oe_safe;     /* 1 = PCA9685 outputs disabled; latched until re-arm */
    _Atomic uint32_t last_trip;   /* enum ul_trip */
    _Atomic uint64_t trips;       /* times the outputs were cut while armed */
    _Atomic uint64_t arms;        /* accepted re-arms */
    _Atomic uint64_t arm_refused; /* re-arms refused (loop not healthy) */
    _Atomic uint64_t trip_ns;     /* time of the last cut */
};

/* /sp2k_setpoint, written by loopd */
struct ul_setpoint_shm {
    struct ul_hdr hdr;
    _Atomic int32_t setpoint_mdeg;
};

/*
 * Writer side: create the object if needed (mode 0644), map it read-write and
 * initialise it once (zeroes, then `init` if given, then the magic). A
 * restarted writer reuses the object and its contents. NULL on error.
 */
void *ul_shm_create(const char *name, unsigned size, void (*init)(void *));
/*
 * Reader side: map an existing object read-only. Waits up to `wait_ms` for it
 * to exist and be initialised (init time only). NULL on error or timeout.
 */
const void *ul_shm_attach(const char *name, unsigned size, unsigned wait_ms);

/* Seqlock writer/reader. Readers try at most `tries` times; false = no consistent copy. */
void ul_sample_write(struct ul_seq_sample *box, const struct ul_sample *v);
bool ul_sample_read(const struct ul_seq_sample *box, struct ul_sample *out, unsigned tries);
/*
 * The control loop's read: like ul_sample_read, but if the writer is mid-write
 * it keeps trying for up to `max_ns` (a bounded spin, never a sleep or a wait
 * on the writer). jointd's write takes a few microseconds; see
 * results/staleprobe-qnx-20261209-080747.txt. false = still no consistent copy.
 */
#define UL_SAMPLE_WAIT_NS 10000ull /* over twice the longest write measured (4.44 us) */
bool ul_sample_read_within(const struct ul_seq_sample *box, struct ul_sample *out, uint64_t max_ns);
void ul_command_write(struct ul_seq_command *box, const struct ul_command *v);
bool ul_command_read(const struct ul_seq_command *box, struct ul_command *out, unsigned tries);
/* Torn-write test hook: begin a sample write (seq goes odd) and never finish it. */
void ul_sample_write_begin_only(struct ul_seq_sample *box, const struct ul_sample *v);

uint64_t ul_now_ns(void);

#endif
