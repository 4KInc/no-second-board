/*
 * A client of the QNX I2C bus driver (i2c-dwc-rpi5 on the Pi 5) that survives
 * the driver: every transfer has a deadline, and if the driver dies or is
 * restarted the next transfer reconnects by itself.
 *
 * Used by jointd and by i2c_traffic.
 */
#ifndef I2C_BUS_H
#define I2C_BUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct i2c_bus {
    const char *path;     /* e.g. "/dev/i2c1" */
    unsigned speed_hz;    /* requested on every (re)connect, e.g. 400000 */
    uint64_t timeout_ns;  /* per-transfer deadline (send + reply) */
    int fd;               /* -1 while disconnected */

    /* counters */
    uint64_t xfers, ok, nack, timeouts, lost, reconnects;
    uint64_t down_since_ns;  /* 0 while connected */
    uint64_t last_outage_ns; /* length of the last outage */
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
void i2c_bus_close(struct i2c_bus *b);

#endif
