/*
 * fault_injector: breaks things on purpose and marks the instant on a GPIO
 * pin, so the logic analyzer measures fault -> OE (time-to-safe) externally.
 *
 *   fault_injector crash  <target>   SIGSEGV: the process dies as if it faulted
 *   fault_injector freeze <target>   SIGSTOP: the process hangs (still alive, holds its resources)
 *   fault_injector thaw   <target>   SIGCONT
 *   fault_injector kill   <target>   SIGKILL
 *   fault_injector spin   <seconds>  busy threads at FIFO 55 on cores 0, 1, 2 (never the loop's core 3)
 *
 * <target>: jointd | control_loop | watchdog | loopd | <pid>
 * (for a BSP driver pass its pid, e.g. from `pidin ar | grep i2c-dwc-rpi5`).
 * Add -s as the last argument to simulate the marker pin.
 */
#include "rp1_gpio.h"
#include "ul_rt.h"
#include "ul_status.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct rp1_gpio g_gpio;

static void mark(void)
{
    rp1_gpio_toggle(&g_gpio, UL_GPIO_MARKER);
}

static pid_t resolve(const char *target)
{
    if (isdigit((unsigned char)target[0]))
        return (pid_t)atoi(target);
    struct ul_views v = { 0 };
    ul_views_attach(&v);
    if (strcmp(target, "jointd") == 0 && v.smp)
        return atomic_load(&v.smp->hdr.pid);
    if (strcmp(target, "control_loop") == 0 && v.cmd)
        return atomic_load(&v.cmd->hdr.pid);
    if (strcmp(target, "watchdog") == 0 && v.sup)
        return atomic_load(&v.sup->hdr.pid);
    if (strcmp(target, "loopd") == 0 && v.spt)
        return atomic_load(&v.spt->hdr.pid);
    return 0;
}

static int signal_target(const char *verb, int sig, const char *target)
{
    pid_t pid = resolve(target);
    if (pid <= 0) {
        fprintf(stderr, "fault_injector: %s is not running\n", target);
        return 1;
    }
    mark(); /* the marker edge is the instant of the fault */
    if (kill(pid, sig) != 0) {
        fprintf(stderr, "fault_injector: %s %s (%d): %s\n", verb, target, (int)pid, strerror(errno));
        return 1;
    }
    printf("fault_injector: %s %s (pid %d), marker toggled\n", verb, target, (int)pid);
    return 0;
}

#define SPIN_PRIO    55 /* above jointd, loopd and the AI; below the loop (60) and watchdog (61) */
#define SPIN_CONTROL 56 /* the controlling thread must outrank its own spinners */

static volatile int g_spin_stop;
static void *spinner(void *arg)
{
    /* Each thread starts at the creator's core and priority (SPIN_CONTROL),
     * moves to its own core, then drops to SPIN_PRIO. One core per thread:
     * QNX 8 takes a runmask of one CPU or all CPUs (other sets need a cluster
     * in the boot image). */
    ul_rt_pin_core((unsigned)(uintptr_t)arg);
    ul_rt_fifo(SPIN_PRIO);
    volatile unsigned long x = 0;
    while (!g_spin_stop)
        x++;
    return NULL;
}

static int spin(unsigned seconds)
{
    /* Lesson from the first soak: if the controller runs at the spinners'
     * priority on a spinner's core, a spinner that starts first starves it
     * and the load can never be stopped. So the controller sits one level
     * above the spinners; it is asleep almost all the time. */
    if (ul_rt_pin_core(0) != 0 || ul_rt_fifo(SPIN_CONTROL) != 0) {
        perror("fault_injector: spin setup");
        return 1;
    }
    pthread_t t[3];
    mark();
    for (int i = 0; i < 3; i++)
        pthread_create(&t[i], NULL, spinner, (void *)(uintptr_t)i);
    printf("fault_injector: spinning 3 threads at FIFO 55 on cores 0-2 for %u s\n", seconds);
    fflush(stdout);
    sleep(seconds);
    g_spin_stop = 1;
    for (int i = 0; i < 3; i++)
        pthread_join(t[i], NULL);
    mark();
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s crash|freeze|thaw|kill <jointd|control_loop|watchdog|loopd|pid> [-s]\n"
                        "       %s spin <seconds> [-s]\n", argv[0], argv[0]);
        return 2;
    }
    bool sim = argc > 3 && strcmp(argv[argc - 1], "-s") == 0;
    if (!rp1_gpio_open(&g_gpio, sim) || !rp1_gpio_output(&g_gpio, UL_GPIO_MARKER, false)) {
        perror("fault_injector: RP1 GPIO (run as root, or -s to simulate)");
        return 1;
    }

    const char *verb = argv[1], *arg = argv[2];
    if (strcmp(verb, "crash") == 0)
        return signal_target("crashed (SIGSEGV)", SIGSEGV, arg);
    if (strcmp(verb, "freeze") == 0)
        return signal_target("froze (SIGSTOP)", SIGSTOP, arg);
    if (strcmp(verb, "thaw") == 0)
        return signal_target("thawed (SIGCONT)", SIGCONT, arg);
    if (strcmp(verb, "kill") == 0)
        return signal_target("killed (SIGKILL)", SIGKILL, arg);
    if (strcmp(verb, "spin") == 0)
        return spin((unsigned)atoi(arg));

    fprintf(stderr, "fault_injector: unknown fault '%s'\n", verb);
    return 2;
}
