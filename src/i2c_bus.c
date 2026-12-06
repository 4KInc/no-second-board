/* i2c_bus: the parts that are the same on QNX and Linux (bookkeeping and the
 * hang guard). The transfers are in i2c_bus_qnx.c / i2c_bus_linux.c. */
#include "i2c_bus.h"
#include "ul_shm.h" /* ul_now_ns */

#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

void i2c_bus_init(struct i2c_bus *b, const char *path, unsigned speed_hz, uint64_t timeout_ns)
{
    memset(b, 0, sizeof(*b));
    b->path = path;
    b->speed_hz = speed_hz;
    b->timeout_ns = timeout_ns;
    b->fd = -1; /* first connect is not counted as a reconnect */
}

void i2c_bus_close(struct i2c_bus *b)
{
    if (b->fd != -1)
        close(b->fd);
    b->fd = -1;
}

void i2c_bus_mark_down(struct i2c_bus *b)
{
    i2c_bus_close(b);
    if (b->down_since_ns == 0) {
        b->down_since_ns = ul_now_ns();
        b->lost++;
    }
}

void i2c_bus_connected(struct i2c_bus *b, pid_t server_pid)
{
    atomic_store(&b->server_pid, server_pid);
    if (b->down_since_ns) {
        b->last_outage_ns = ul_now_ns() - b->down_since_ns;
        b->down_since_ns = 0;
        b->reconnects++;
    }
}

static void *guard_thread(void *arg)
{
    struct i2c_bus *b = arg;
    struct timespec tick = { 0, 2000000 }; /* 2 ms */
    for (;;) {
        nanosleep(&tick, NULL);
        uint64_t since = atomic_load(&b->inflight_since_ns);
        pid_t pid = atomic_load(&b->server_pid);
        if (since == 0 || pid <= 0 || ul_now_ns() - since < b->hang_ns)
            continue;
        /* Stuck inside the driver: kill it once, then wait for this transfer
         * to come back (it returns as soon as the driver is gone). */
        if (kill(pid, SIGKILL) == 0)
            atomic_fetch_add(&b->hang_kills, 1);
        atomic_store(&b->server_pid, 0);
    }
    return NULL;
}

int i2c_bus_guard_start(struct i2c_bus *b, uint64_t hang_ns)
{
    b->hang_ns = hang_ns;
    pthread_t t;
    int rc = pthread_create(&t, NULL, guard_thread, b);
    if (rc == 0)
        pthread_detach(t);
    return rc;
}
