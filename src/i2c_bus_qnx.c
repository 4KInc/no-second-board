/* QNX transport for i2c_bus: devctlv() to the i2c-dwc-rpi5 driver process. */
#include "i2c_bus.h"
#include "ul_shm.h" /* ul_now_ns */

#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <hw/i2c.h>
#include <string.h>
#include <time.h>
#include <sys/neutrino.h>
#include <unistd.h>

static bool connect_bus(struct i2c_bus *b)
{
    if (b->fd != -1)
        return true;
    int fd = open(b->path, O_RDWR);
    if (fd == -1)
        return false;
    /* The bus speed is per client in the QNX I2C framework: ask on every connect. */
    unsigned speed = b->speed_hz;
    if (speed && devctl(fd, DCMD_I2C_SET_BUS_SPEED, &speed, sizeof(speed), NULL) != EOK) {
        close(fd);
        return false;
    }
    b->fd = fd;
    /* The driver is a process: remember it, so the hang guard can kill it. */
    struct _server_info si;
    i2c_bus_connected(b, ConnectServerInfo(0, fd, &si) == fd ? si.pid : 0);
    return true;
}

/* devctlv with a deadline on both the send and the reply phase. */
static int devctlv_deadline(struct i2c_bus *b, int dcmd, int sparts, int rparts, const iov_t *siov, const iov_t *riov)
{
    uint64_t to = b->timeout_ns;
    atomic_store(&b->inflight_since_ns, ul_now_ns());
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &to, NULL);
    int rc = devctlv(b->fd, dcmd, sparts, rparts, siov, riov, NULL);
    atomic_store(&b->inflight_since_ns, 0);
    return rc;
}

static enum i2c_result classify(struct i2c_bus *b, int rc)
{
    switch (rc) {
    case EOK:
        b->ok++;
        return I2C_OK;
    case ETIMEDOUT:
        b->timeouts++;
        /* The transfer may still be inside the driver; drop this connection so
         * a late reply can never be taken for the next one. */
        i2c_bus_close(b);
        return I2C_TIMEOUT;
    case EBADF:
    case ESRCH:
    case ENOTCONN:
    case ECONNRESET:
    case ENOENT:
    case EHOSTDOWN:
        i2c_bus_mark_down(b);
        return I2C_DOWN;
    default: /* EIO and friends: the driver is alive, the bus said no */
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
    i2c_sendrecv_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.slave.addr = addr;
    hdr.slave.fmt = I2C_ADDRFMT_7BIT;
    hdr.send_len = (uint32_t)wlen;
    hdr.recv_len = (uint32_t)rlen;
    hdr.stop = 1;
    iov_t siov[2], riov[2];
    SETIOV(&siov[0], &hdr, sizeof(hdr));
    SETIOV(&siov[1], (void *)w, wlen);
    SETIOV(&riov[0], &hdr, sizeof(hdr));
    SETIOV(&riov[1], r, rlen);
    return classify(b, devctlv_deadline(b, DCMD_I2C_SENDRECV, 2, 2, siov, riov));
}

enum i2c_result i2c_bus_write(struct i2c_bus *b, unsigned addr, const void *w, size_t wlen)
{
    b->xfers++;
    if (!connect_bus(b)) {
        i2c_bus_mark_down(b);
        return I2C_DOWN;
    }
    i2c_send_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.slave.addr = addr;
    hdr.slave.fmt = I2C_ADDRFMT_7BIT;
    hdr.len = (uint32_t)wlen;
    hdr.stop = 1;
    iov_t siov[2];
    SETIOV(&siov[0], &hdr, sizeof(hdr));
    SETIOV(&siov[1], (void *)w, wlen);
    return classify(b, devctlv_deadline(b, DCMD_I2C_SEND, 2, 0, siov, NULL));
}

enum i2c_result i2c_bus_read(struct i2c_bus *b, unsigned addr, void *r, size_t rlen)
{
    b->xfers++;
    if (!connect_bus(b)) {
        i2c_bus_mark_down(b);
        return I2C_DOWN;
    }
    i2c_recv_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.slave.addr = addr;
    hdr.slave.fmt = I2C_ADDRFMT_7BIT;
    hdr.len = (uint32_t)rlen;
    hdr.stop = 1;
    iov_t siov[1], riov[2];
    SETIOV(&siov[0], &hdr, sizeof(hdr));
    SETIOV(&riov[0], &hdr, sizeof(hdr));
    SETIOV(&riov[1], r, rlen);
    return classify(b, devctlv_deadline(b, DCMD_I2C_RECV, 1, 2, siov, riov));
}
