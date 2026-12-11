#include "i2c_recover.h"

#include <stddef.h>

#define HALF_US 5u      /* 100 kHz: slower than the bus normally runs, fine for any chip */
#define STRETCH_US 1000u /* how long a chip may hold SCL low (clock stretching) */

/* Release SCL and wait for it to go high; false if something holds it low. */
static bool scl_high(const struct i2c_recover_io *io)
{
    io->scl(io->ctx, true);
    for (unsigned t = 0; t < STRETCH_US; t += HALF_US) {
        if (io->get_scl(io->ctx))
            return true;
        io->delay_us(io->ctx, HALF_US);
    }
    return io->get_scl(io->ctx);
}

enum i2c_recover_result i2c_recover_bus(const struct i2c_recover_io *io, unsigned *clocks)
{
    unsigned n = 0;
    if (clocks)
        *clocks = 0;
    io->sda(io->ctx, true);
    if (!scl_high(io))
        return I2C_RECOVER_SCL_STUCK;
    io->delay_us(io->ctx, HALF_US);
    if (io->get_sda(io->ctx))
        return I2C_RECOVER_IDLE; /* a free bus is left exactly as it was */

    /* Clock the chip to the end of its byte: it lets go of SDA on a low phase
     * and the line is read back while SCL is high. */
    while (!io->get_sda(io->ctx) && n < I2C_RECOVER_MAX_CLOCKS) {
        io->scl(io->ctx, false);
        io->delay_us(io->ctx, HALF_US);
        n++;
        if (!scl_high(io)) {
            if (clocks)
                *clocks = n;
            return I2C_RECOVER_SCL_STUCK;
        }
        io->delay_us(io->ctx, HALF_US);
    }
    if (clocks)
        *clocks = n;
    if (!io->get_sda(io->ctx))
        return I2C_RECOVER_SDA_STUCK;

    /* STOP: SDA goes low while SCL is low (not a START), then high while SCL is high. */
    io->scl(io->ctx, false);
    io->delay_us(io->ctx, HALF_US);
    io->sda(io->ctx, false);
    io->delay_us(io->ctx, HALF_US);
    if (!scl_high(io)) {
        io->sda(io->ctx, true);
        return I2C_RECOVER_SCL_STUCK;
    }
    io->delay_us(io->ctx, HALF_US);
    io->sda(io->ctx, true);
    io->delay_us(io->ctx, HALF_US);
    return I2C_RECOVER_FREED;
}

const char *i2c_recover_name(enum i2c_recover_result r)
{
    switch (r) {
    case I2C_RECOVER_IDLE: return "bus idle, nothing sent";
    case I2C_RECOVER_FREED: return "SDA released, STOP sent";
    case I2C_RECOVER_SDA_STUCK: return "SDA still low after 9 clocks";
    case I2C_RECOVER_SCL_STUCK: return "SCL held low";
    }
    return "?";
}
