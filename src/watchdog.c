/*
 * watchdog: owns the PCA9685 OE pin (active low, pulled up on the board).
 *
 * OE high = PCA9685 outputs disabled = servo de-energized = safe.
 * The safe state LATCHES. Outputs go on only on a re-arm (an event from loopd
 * after a write to /dev/loop/arm), and only if at that moment
 *   - heartbeat events from control_loop are arriving, and
 *   - control_loop is not requesting the safe state.
 * While armed, a missing heartbeat (3 periods, 6 ms) or a safe request cuts the
 * outputs and latches again (trip reason: heartbeat lost, loop requested safe, or
 * angle_implausible when the loop's reason is jointd's implausible-angle flag). Nothing turns them back on by itself.
 *
 * The pin is written through RP1 registers directly, so the safety path uses
 * neither the I2C bus nor any driver process.
 *
 * Known gap (stated in the README): if this process itself is killed, RP1 keeps
 * the pin at its last level. A restarted watchdog drives OE high first thing,
 * so the exposure is the restart time. The OE pull-up covers a dead or
 * unpowered Pi, not a dead watchdog; the hardware watchdog closes that.
 */
#include "os.h"
#include "rp1_gpio.h"
#include "ul_rt.h"
#include "ul_shm.h"

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HB_TIMEOUT_NS (3ull * UL_PERIOD_NS) /* default: 3 missed heartbeats (6 ms) */

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static void sup_init(void *p)
{
    struct ul_supervisor_shm *s = p;
    atomic_store(&s->oe_safe, 1u);
    atomic_store(&s->last_trip, UL_TRIP_BOOT);
}

static const char *trip_name(unsigned t)
{
    switch (t) {
    case UL_TRIP_BOOT: return "start-up";
    case UL_TRIP_HEARTBEAT: return "heartbeat lost";
    case UL_TRIP_LOOP_REQUEST: return "loop requested safe";
    case UL_TRIP_ANGLE_IMPLAUSIBLE: return "angle_implausible (loop requested safe)";
    default: return "none";
    }
}

int main(int argc, char **argv)
{
    unsigned core = 2;
    int prio = UL_PRIO_WATCHDOG;
    bool sim_gpio = false, verbose = false;
    uint64_t hb_timeout_ns = HB_TIMEOUT_NS;
    int opt;
    while ((opt = getopt(argc, argv, "c:p:t:svh")) != -1) {
        switch (opt) {
        case 'c': core = (unsigned)atoi(optarg); break;
        case 'p': prio = atoi(optarg); break;
        case 's': sim_gpio = true; break;
        case 'v': verbose = true; break;
        case 't': {
            long ms = atol(optarg);
            if (ms < 1 || ms > 1000) { fprintf(stderr, "watchdog: -t takes 1..1000 ms\n"); return 2; }
            hb_timeout_ns = (uint64_t)ms * 1000000ull;
            break;
        }
        default:
            fprintf(stderr, "usage: %s [-c core] [-p prio] [-t ms] [-s] [-v]\n"
                            "  -t ms  heartbeat timeout (default 6 = 3 loop periods; raise only for test VMs)\n",
                    argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    struct rp1_gpio gpio;
    /* Safe (high) from the first instant, before anything else. */
    if (!rp1_gpio_open(&gpio, sim_gpio) || !rp1_gpio_output(&gpio, UL_GPIO_OE, true)) {
        perror("watchdog: RP1 GPIO (run as root, or -s to simulate)");
        return 1;
    }

    struct ul_supervisor_shm *sup = ul_shm_create(UL_SHM_SUPERVISOR, sizeof(*sup), sup_init);
    if (!sup) { perror("watchdog: " UL_SHM_SUPERVISOR); return 1; }
    atomic_store(&sup->oe_safe, 1u); /* restarted watchdog: latched safe again */
    atomic_store(&sup->last_trip, UL_TRIP_BOOT);

    struct os_chan chan;
    if (os_chan_open(&chan, UL_WATCHDOG_NAME) != 0) { perror("watchdog: event channel"); return 1; }

    if (ul_rt_pin_core(core) != 0) { perror("watchdog: runmask"); return 1; }
    if (ul_rt_fifo(prio) != 0) { perror("watchdog: SCHED_FIFO"); return 1; }
    if (ul_rt_lock_memory(16384) != 0) { perror("watchdog: mlockall"); return 1; }

    printf("watchdog: %s, core %u, SCHED_FIFO %d, OE on GPIO%d (%s), timeout %llu us, latched until re-arm\n", OS_NAME, core,
           prio, UL_GPIO_OE, gpio.simulated ? "simulated" : "RP1", (unsigned long long)(hb_timeout_ns / 1000));
    fflush(stdout);

    const struct ul_commands_shm *cmd = NULL; /* mapped on the first heartbeat */
    bool armed = false;
    bool hb_ok = false;
    while (!g_stop) {
        struct os_event ev;
        int got = os_chan_recv(&chan, hb_timeout_ns, &ev);
        bool arm_request = false;

        if (got == OS_RECV_TIMEOUT) {
            hb_ok = false; /* no heartbeat within the timeout */
        } else if (got == OS_RECV_EVENT) {
            switch (ev.code) {
            case UL_PULSE_HEARTBEAT:
                hb_ok = true;
                if (!cmd)
                    cmd = ul_shm_attach(UL_SHM_COMMANDS, sizeof(*cmd), 0);
                break;
            case UL_PULSE_ARM:
                arm_request = true;
                break;
            default:
                break;
            }
        }

        bool loop_wants_safe = !cmd || atomic_load_explicit(&cmd->safe_request, memory_order_acquire) != 0;

        if (armed && (!hb_ok || loop_wants_safe)) {
            rp1_gpio_set(&gpio, UL_GPIO_OE); /* cut first, book-keep after */
            armed = false;
            unsigned why = !hb_ok ? UL_TRIP_HEARTBEAT
                         : cmd && atomic_load_explicit(&cmd->safe_reason, memory_order_acquire) == UL_SAFE_ANGLE
                             ? UL_TRIP_ANGLE_IMPLAUSIBLE : UL_TRIP_LOOP_REQUEST;
            atomic_store_explicit(&sup->oe_safe, 1u, memory_order_release);
            atomic_store(&sup->last_trip, why);
            atomic_store(&sup->trip_ns, ul_now_ns());
            atomic_fetch_add(&sup->trips, 1u);
            if (verbose) {
                printf("watchdog: OE HIGH, outputs off, latched (%s)\n", trip_name(why));
                fflush(stdout);
            }
        }

        if (arm_request && !armed) {
            if (hb_ok && !loop_wants_safe) {
                atomic_store_explicit(&sup->oe_safe, 0u, memory_order_release);
                rp1_gpio_clr(&gpio, UL_GPIO_OE);
                armed = true;
                atomic_store(&sup->last_trip, UL_TRIP_NONE);
                atomic_fetch_add(&sup->arms, 1u);
                if (verbose) {
                    printf("watchdog: re-armed, OE LOW, outputs on\n");
                    fflush(stdout);
                }
            } else {
                atomic_fetch_add(&sup->arm_refused, 1u);
                if (verbose) {
                    printf("watchdog: re-arm refused (%s)\n", !hb_ok ? "no heartbeat" : "loop requests safe");
                    fflush(stdout);
                }
            }
        }
    }

    rp1_gpio_set(&gpio, UL_GPIO_OE);
    atomic_store(&sup->oe_safe, 1u);
    atomic_store(&sup->hdr.pid, 0);
    printf("watchdog: stopped, OE high, %llu trips, %llu arms\n", (unsigned long long)atomic_load(&sup->trips),
           (unsigned long long)atomic_load(&sup->arms));
    return 0;
}
