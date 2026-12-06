/* Linux transport for i2c_bus: ioctl(I2C_RDWR) on /dev/i2c-N, i.e. straight
 * into the kernel's i2c-designware driver. */
#include "i2c_bus.h"
#include "ul_shm.h" /* ul_now_ns */

#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static bool connect_bus(struct i2c_bus *b)
{
    if (b->fd != -1)
        return true;
    int fd = open(b->path, O_RDWR | O_CLOEXEC);
    if (fd == -1)
        return false;
    /* Adapter timeout, in units of 10 ms (the kernel's granularity here).
     * The bus speed is fixed by the device tree; speed_hz is only reported. */
    unsigned long ticks = (unsigned long)((b->timeout_ns + 9999999ull) / 10000000ull);
    if (ticks == 0)
        ticks = 1;
    ioctl(fd, I2C_TIMEOUT, ticks); /* best effort: older adapters ignore it */
    b->fd = fd;
    i2c_bus_connected(b, 0); /* no driver process to remember */
    return true;
}

static int rdwr(struct i2c_bus *b, struct i2c_msg *msgs, unsigned n)
{
    struct i2c_rdwr_ioctl_data d = { msgs, n };
    atomic_store(&b->inflight_since_ns, ul_now_ns());
    int rc = ioctl(b->fd, I2C_RDWR, &d) < 0 ? errno : 0;
    atomic_store(&b->inflight_since_ns, 0);
    return rc;
}

static enum i2c_result classify(struct i2c_bus *b, int rc)
{
    switch (rc) {
    case 0:
        b->ok++;
        return I2C_OK;
    case ETIMEDOUT:
        /* The kernel finished (aborted) the transfer before returning, so the
         * connection stays usable: no late reply can arrive. */
        b->timeouts++;
        return I2C_TIMEOUT;
    case EBADF:
    case ENODEV:
    case ENOENT:
    case ESHUTDOWN:
        i2c_bus_mark_down(b);
        return I2C_DOWN;
    default: /* EREMOTEIO (NACK), EIO, EAGAIN (arbitration): the bus said no */
        b->nack++;
        return I2C_NACK;
    }
}

enum i2c_result i2c_bus_xfer(struct i2c_bus *b, unsigned addr, const void *w, size_t wlen, void *r, size_t rlen)
{
    b->xfers++;
    if (!connect_bus(b)) {
        i2c_bus_mark_down(b);
        return I2C_DOWN;
    }
    struct i2c_msg m[2] = {
        { (uint16_t)addr, 0, (uint16_t)wlen, (uint8_t *)w },
        { (uint16_t)addr, I2C_M_RD, (uint16_t)rlen, (uint8_t *)r },
    };
    return classify(b, rdwr(b, m, 2)); /* repeated start between the two */
}

enum i2c_result i2c_bus_write(struct i2c_bus *b, unsigned addr, const void *w, size_t wlen)
{
    b->xfers++;
    if (!connect_bus(b)) {
        i2c_bus_mark_down(b);
        return I2C_DOWN;
    }
    struct i2c_msg m = { (uint16_t)addr, 0, (uint16_t)wlen, (uint8_t *)w };
    return classify(b, rdwr(b, &m, 1));
}

enum i2c_result i2c_bus_read(struct i2c_bus *b, unsigned addr, void *r, size_t rlen)
{
    b->xfers++;
    if (!connect_bus(b)) {
        i2c_bus_mark_down(b);
        return I2C_DOWN;
    }
    struct i2c_msg m = { (uint16_t)addr, I2C_M_RD, (uint16_t)rlen, (uint8_t *)r };
    return classify(b, rdwr(b, &m, 1));
}
