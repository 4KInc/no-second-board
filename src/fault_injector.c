/*
 * fault_injector: breaks things on purpose and marks the instant on a GPIO
 * pin, so the logic analyzer measures fault -> OE (time-to-safe) externally.
 *
 *   fault_injector kill-jointd      SIGKILL jointd
 *   fault_injector kill-ai          SIGKILL ai_advisor
 *   fault_injector kill-pid <pid>   SIGKILL any process (e.g. i2c-dwc-rpi5)
 *   fault_injector spin <seconds>   burn every core except the loop's at high priority
 *
 * More faults (malloc storm, hung message, message flood) land on day 3.
 */
#include "rp1_gpio.h"
#include "ul_rt.h"
#include "ul_shm.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct rp1_gpio g_gpio;

static void mark(void)
{
    rp1_gpio_toggle(&g_gpio, UL_GPIO_MARKER);
}

static int kill_pid(pid_t pid, const char *what)
{
    if (pid <= 0) {
        fprintf(stderr, "fault_injector: %s is not running\n", what);
        return 1;
    }
    mark();
    if (kill(pid, SIGKILL) != 0) {
        fprintf(stderr, "fault_injector: kill %s (%d): %s\n", what, (int)pid, strerror(errno));
        return 1;
    }
    printf("fault_injector: killed %s (pid %d), marker toggled\n", what, (int)pid);
    return 0;
}

static volatile int g_spin_stop;
static void *spinner(void *arg)
{
    (void)arg;
    volatile unsigned long x = 0;
    while (!g_spin_stop)
        x++;
    return NULL;
}

static int spin(unsigned seconds)
{
    /* Three busy threads at a priority above jointd and the AI but below the
     * loop, on cores 0-2. The loop's core is left alone by the runmask, and the
     * point is that nothing it depends on can stall it. */
    if (ul_rt_runmask(0x7u) != 0 || ul_rt_fifo(55) != 0) {
        perror("fault_injector: spin setup");
        return 1;
    }
    pthread_t t[3];
    mark();
    for (int i = 0; i < 3; i++)
        pthread_create(&t[i], NULL, spinner, NULL);
    printf("fault_injector: spinning 3 threads at FIFO 55 for %u s\n", seconds);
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
    if (argc < 2) {
        fprintf(stderr, "usage: %s kill-jointd | kill-ai | kill-pid <pid> | spin <seconds> [-s]\n", argv[0]);
        return 2;
    }
    bool sim = argc > 2 && strcmp(argv[argc - 1], "-s") == 0;
    if (!rp1_gpio_open(&g_gpio, sim) || !rp1_gpio_output(&g_gpio, UL_GPIO_MARKER, false)) {
        perror("fault_injector: RP1 GPIO (run as root, or -s to simulate)");
        return 1;
    }
    struct ul_shm *shm = ul_shm_open(false);
    if (!shm) {
        perror("fault_injector: shared memory (is the stack running?)");
        return 1;
    }

    if (strcmp(argv[1], "kill-jointd") == 0)
        return kill_pid(atomic_load(&shm->pid_jointd), "jointd");
    if (strcmp(argv[1], "kill-ai") == 0)
        return kill_pid(atomic_load(&shm->pid_ai), "ai_advisor");
    if (strcmp(argv[1], "kill-pid") == 0 && argc > 2)
        return kill_pid((pid_t)atoi(argv[2]), argv[2]);
    if (strcmp(argv[1], "spin") == 0 && argc > 2)
        return spin((unsigned)atoi(argv[2]));

    fprintf(stderr, "fault_injector: unknown fault '%s'\n", argv[1]);
    return 2;
}
