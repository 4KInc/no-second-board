/* i2c_recover against a simulated chip stuck part way through a byte. */
#include "i2c_recover.h"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define EXPECT(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* Wired-AND lines: each is high only if neither the master nor the chip pulls it low. */
struct sim {
    bool m_scl, m_sda;  /* master released? */
    int hold_bits;      /* chip holds SDA low until it has seen this many more SCL falls; <0: forever */
    bool chip_scl_low;  /* chip holds SCL low (forever) */
    unsigned falls, starts, stops;
};

static bool scl_line(struct sim *s) { return s->m_scl && !s->chip_scl_low; }
static bool sda_line(struct sim *s) { return s->m_sda && s->hold_bits == 0; }

static void set_scl(void *c, bool rel)
{
    struct sim *s = c;
    bool before = scl_line(s);
    s->m_scl = rel;
    if (before && !scl_line(s)) {
        s->falls++;
        if (s->hold_bits > 0)
            s->hold_bits--; /* the chip shifts to its next bit on the falling edge */
    }
}

static void set_sda(void *c, bool rel)
{
    struct sim *s = c;
    bool before = sda_line(s);
    s->m_sda = rel;
    bool after = sda_line(s);
    if (scl_line(s) && before && !after)
        s->starts++;
    if (scl_line(s) && !before && after)
        s->stops++;
}

static bool get_scl(void *c) { return scl_line(c); }
static bool get_sda(void *c) { return sda_line(c); }
static void delay(void *c, unsigned us) { (void)c; (void)us; }

static enum i2c_recover_result run(struct sim *s, unsigned *clocks)
{
    s->m_scl = s->m_sda = true;
    struct i2c_recover_io io = { s, set_scl, set_sda, get_scl, get_sda, delay };
    return i2c_recover_bus(&io, clocks);
}

int main(void)
{
    unsigned clk;

    struct sim idle = { .hold_bits = 0 };
    EXPECT(run(&idle, &clk) == I2C_RECOVER_IDLE);
    EXPECT(clk == 0 && idle.falls == 0 && idle.starts == 0 && idle.stops == 0); /* a free bus is not touched */

    for (int k = 1; k <= 9; k++) {
        struct sim s = { .hold_bits = k };
        EXPECT(run(&s, &clk) == I2C_RECOVER_FREED);
        EXPECT(clk == (unsigned)k);
        EXPECT(s.starts == 0); /* never a START: the chip must not see a new transfer */
        EXPECT(s.stops == 1);
        EXPECT(s.m_scl && s.m_sda); /* both lines released at the end */
    }

    struct sim stuck = { .hold_bits = -1 };
    EXPECT(run(&stuck, &clk) == I2C_RECOVER_SDA_STUCK);
    EXPECT(clk == I2C_RECOVER_MAX_CLOCKS && stuck.m_scl && stuck.m_sda);

    struct sim scl = { .hold_bits = 3, .chip_scl_low = true };
    EXPECT(run(&scl, &clk) == I2C_RECOVER_SCL_STUCK);
    EXPECT(clk == 0 && scl.m_sda);

    if (fails)
        return 1;
    printf("test_i2c_recover: ok\n");
    return 0;
}
