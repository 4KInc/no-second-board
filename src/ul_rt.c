#include "ul_rt.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>

#include "os.h"

int ul_rt_runmask(unsigned mask)
{
    /* This thread and any thread it creates stay on the cores in `mask`. */
    return os_set_affinity(mask);
}

int ul_rt_pin_core(unsigned core)
{
    if (core >= 32)
        return -1;
    return ul_rt_runmask(1u << core);
}

int ul_rt_fifo(int prio)
{
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = prio;
    int rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    return 0;
}

int ul_rt_lock_memory(unsigned stack_bytes)
{
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0)
        return -1;
    /* Touch the stack now so the loop never faults it in later. */
    volatile unsigned char buf[stack_bytes > 65536 ? 65536 : stack_bytes];
    for (unsigned i = 0; i < sizeof(buf); i += 64)
        buf[i] = 0;
    return 0;
}
