/*
 * An I2C client that survives the bus driver: every transfer has a deadline,
 * and if the driver dies or is restarted the next transfer reconnects by itself.
 *
 *   QNX    (i2c_bus_qnx.c)    devctlv() to i2c-dwc-rpi5, a user-space driver
 *                             process that can crash, be killed and restarted.
 *   Linux  (i2c_bus_linux.c)  ioctl(I2C_RDWR) into the kernel's designware
 *                             driver. There is no driver process: server_pid
 *                             stays 0, so the hang guard never fires, and a
 *                             driver fault is a kernel fault. Bus speed comes
 *                             from the device tree (dtparam=i2c_arm_baudrate),
 *                             and the timeout is the adapter's, in 10 ms steps.
 *
 * Used by jointd, jointcal and i2c_traffic.
 */
#ifndef I2C_BUS_H
#define I2C_BUS_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct i2c_bus {
    const char *path;     /* e.g. "/dev/i2c1" */
    unsigned speed_hz;    /* requested on every (re)connect, e.g. 400000 */
    uint64_t timeout_ns;  /* per-transfer deadline (send + reply) */
    int fd;               /* -1 while disconnected */

    /* counters */
    uint64_t xfers, ok, nack, timeouts, lost, reconnects;
    uint64_t down_since_ns;  /* 0 while connected */
    uint64_t last_outage_ns; /* length of the last outage */

    /* Hang guard (optional, see i2c_bus_guard_start). A transfer the driver
     * has received cannot be timed out: the client stays REPLY-blocked until
     * the driver replies, and a frozen driver never does. So the guard thread
     * kills the driver when a transfer is stuck; SLM restarts it, and the
     * stuck transfer returns as I2C_DOWN. */
    _Atomic uint64_t inflight_since_ns; /* 0 when no transfer is in the driver */
    _Atomic pid_t server_pid;           /* the driver this connection talks to */
    _Atomic uint64_t hang_kills;
    uint64_t hang_ns;
};

enum i2c_result {
    I2C_OK = 0,
    I2C_NACK,    /* the driver answered, the transfer failed (no device, bus error) */
    I2C_TIMEOUT, /* the driver did not answer within timeout_ns (frozen?) */
    I2C_DOWN,    /* no driver: /dev/i2cN is gone or the connection broke */
};

void i2c_bus_init(struct i2c_bus *b, const char *path, unsigned speed_hz, uint64_t timeout_ns);
/* Write `wlen` bytes then read `rlen` bytes from 7-bit address `addr` (repeated start). */
enum i2c_result i2c_bus_xfer(struct i2c_bus *b, unsigned addr, const void *w, size_t wlen, void *r, size_t rlen);
/* Write only. */
enum i2c_result i2c_bus_write(struct i2c_bus *b, unsigned addr, const void *w, size_t wlen);
/* Read only (no register pointer write first). */
enum i2c_result i2c_bus_read(struct i2c_bus *b, unsigned addr, void *r, size_t rlen);
void i2c_bus_close(struct i2c_bus *b);
/* Start a thread that SIGKILLs the bus driver if one transfer has been inside
 * it for longer than hang_ns. Runs at the caller's priority. 0 on success.
 * (On Linux it starts but never has a process to kill.) */
int i2c_bus_guard_start(struct i2c_bus *b, uint64_t hang_ns);

/* For the transports: the connection is gone / a connection was made. */
void i2c_bus_mark_down(struct i2c_bus *b);
void i2c_bus_connected(struct i2c_bus *b, pid_t server_pid);

#endif
