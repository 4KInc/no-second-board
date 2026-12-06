/*
 * watchdog: owns the PCA9685 OE pin (active low, pulled up on the board).
 *
 * OE high = PCA9685 outputs disabled = servo de-energized = safe.
 * It drives OE low (outputs on) only while
 *   - heartbeat pulses from control_loop keep arriving (timeout 3 ms), and
 *   - control_loop is not requesting safe state.
 * The pin is written through RP1 registers directly, so the safety path uses
 * neither the I2C bus nor any driver process.
 *
 * Known gap (stated in the README): if this process itself is killed, RP1 keeps
 * the pin at its last level. A restarted watchdog drives OE high first thing,
 * so the exposure is the restart time. The OE pull-up covers a dead or
 * unpowered Pi, not a dead watchdog. Closing it fully needs the hardware
 * watchdog (BSP wdtkick), which is on the "Could" list.
 */
#include "rp1_gpio.h"
#include "ul_rt.h"
#include "ul_shm.h"

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <unistd.h>

#define HB_TIMEOUT_NS 3000000ull /* 1.5 periods */

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

int main(int argc, char **argv)
{
    unsigned core = 2;
    int prio = 61;
    bool sim_gpio = false, verbose = false;
    int opt;
    while ((opt = getopt(argc, argv, "c:p:svh")) != -1) {
        switch (opt) {
        case 'c': core = (unsigned)atoi(optarg); break;
        case 'p': prio = atoi(optarg); break;
        case 's': sim_gpio = true; break;
        case 'v': verbose = true; break;
        default:
            fprintf(stderr, "usage: %s [-c core] [-p prio] [-s] [-v]\n", argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    struct ul_shm *shm = ul_shm_open(true);
    if (!shm) { perror("watchdog: shared memory"); return 1; }

    struct rp1_gpio gpio;
    /* Safe (high) from the first instant. */
    if (!rp1_gpio_open(&gpio, sim_gpio) || !rp1_gpio_output(&gpio, UL_GPIO_OE, true)) {
        perror("watchdog: RP1 GPIO (run as root, or -s to simulate)");
        return 1;
    }
    atomic_store(&shm->oe_safe, 1u);

    name_attach_t *att = name_attach(NULL, "ul_watchdog", 0);
    if (!att) { perror("watchdog: name_attach"); return 1; }

    if (ul_rt_pin_core(core) != 0) { perror("watchdog: runmask"); return 1; }
    if (ul_rt_fifo(prio) != 0) { perror("watchdog: SCHED_FIFO"); return 1; }
    if (ul_rt_lock_memory(16384) != 0) { perror("watchdog: mlockall"); return 1; }
    atomic_store(&shm->pid_watchdog, (int32_t)getpid());

    printf("watchdog: core %u, SCHED_FIFO %d, OE on GPIO%d (%s), timeout %llu us\n", core, prio, UL_GPIO_OE,
           gpio.simulated ? "simulated" : "RP1", (unsigned long long)(HB_TIMEOUT_NS / 1000));
    fflush(stdout);

    bool safe = true;
    bool hb_ok = false;
    uint64_t asserts = 0;
    union {
        struct _pulse pulse;
        struct _io_connect connect;
        uint16_t type;
        char raw[512];
    } msg;

    while (!g_stop) {
        uint64_t to = HB_TIMEOUT_NS;
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &to, NULL);
        int rcvid = MsgReceive(att->chid, &msg, sizeof(msg), NULL);

        if (rcvid == -1) {
            if (errno == ETIMEDOUT)
                hb_ok = false; /* no heartbeat within the timeout */
        } else if (rcvid == 0) {
            switch (msg.pulse.code) {
            case UL_PULSE_HEARTBEAT:
                hb_ok = true;
                break;
            case _PULSE_CODE_DISCONNECT:
                ConnectDetach(msg.pulse.scoid);
                hb_ok = false;
                break;
            default:
                break;
            }
        } else {
            /* name_open() sends an _IO_CONNECT; accept it, refuse anything else. */
            if (msg.type == _IO_CONNECT)
                MsgReply(rcvid, EOK, NULL, 0);
            else
                MsgError(rcvid, ENOSYS);
        }

        bool want_safe = !hb_ok || atomic_load_explicit(&shm->safe_request, memory_order_acquire) != 0;
        if (want_safe != safe) {
            if (want_safe) {
                rp1_gpio_set(&gpio, UL_GPIO_OE);
                asserts++;
            } else {
                rp1_gpio_clr(&gpio, UL_GPIO_OE);
            }
            safe = want_safe;
            atomic_store_explicit(&shm->oe_safe, safe ? 1u : 0u, memory_order_release);
            if (verbose) {
                printf("watchdog: OE %s (%s)\n", safe ? "HIGH, outputs off" : "LOW, outputs on",
                       !hb_ok ? "heartbeat lost" : safe ? "loop requested safe" : "healthy");
                fflush(stdout);
            }
        }
    }

    rp1_gpio_set(&gpio, UL_GPIO_OE);
    atomic_store(&shm->oe_safe, 1u);
    atomic_store(&shm->pid_watchdog, 0);
    printf("watchdog: stopped, OE high, %llu safe-state entries\n", (unsigned long long)asserts);
    return 0;
}
