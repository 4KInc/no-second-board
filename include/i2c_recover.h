/*
 * I2C bus recovery: free a bus left with SDA held low.
 *
 * When a bus driver dies part way through a transfer, a chip on the bus can be
 * left in the middle of sending a byte, holding SDA low. It lets go only when
 * it has been clocked to the end of that byte. Until then a fresh driver sees a
 * busy bus (on the Pi 5: "dwc_i2c_enable: timeout in disabling I2C adapter")
 * and never comes up. The standard fix (as in the I2C specification, section
 * 3.1.16, and Linux's i2c_generic_scl_recovery): clock SCL up to 9 times until
 * SDA is released, then send a STOP.
 *
 * The lines are open-drain: "release" lets the pull-up take the line high,
 * otherwise the line is driven low. The pin access is passed in, so the
 * algorithm is tested on the host against a simulated chip
 * (tests/test_i2c_recover.c) and run on the Pi through the RP1 registers
 * (src/i2c_recover_main.c).
 *
 * On the Pi 5 the stuck part was in fact the controller, not a chip: after a
 * killed driver the RP1 DesignWare block stayed enabled with a transfer open
 * (STATUS 0x23: master active, TX FIFO empty) while both lines read high.
 * i2c_recover_main.c therefore first aborts and disables the controller, as
 * Linux's i2c-designware does, and only then checks the lines.
 */
#ifndef I2C_RECOVER_H
#define I2C_RECOVER_H

#include <stdbool.h>

struct i2c_recover_io {
    void *ctx;
    void (*scl)(void *ctx, bool release);
    void (*sda)(void *ctx, bool release);
    bool (*get_scl)(void *ctx);
    bool (*get_sda)(void *ctx);
    void (*delay_us)(void *ctx, unsigned us);
};

enum i2c_recover_result {
    I2C_RECOVER_IDLE,      /* SDA and SCL already high: nothing sent */
    I2C_RECOVER_FREED,     /* SDA was low; released after `clocks` pulses, then STOP */
    I2C_RECOVER_SDA_STUCK, /* SDA still low after 9 pulses */
    I2C_RECOVER_SCL_STUCK, /* SCL held low by something else: cannot clock */
};

#define I2C_RECOVER_MAX_CLOCKS 9u

/* Leaves both lines released. `clocks` (may be NULL) gets the pulses sent. */
enum i2c_recover_result i2c_recover_bus(const struct i2c_recover_io *io, unsigned *clocks);

const char *i2c_recover_name(enum i2c_recover_result r);

#endif
