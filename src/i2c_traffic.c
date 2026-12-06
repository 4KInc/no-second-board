/*
 * i2c_traffic: keep live traffic on an I2C bus and report what happens to it,
 * for crashing and freezing the bus driver underneath.
 *
 *   i2c_traffic [-b /dev/i2c1] [-a 0x48] [-p period_us] [-t timeout_ms] [-s speed_hz] [-n seconds]
 *               [-g hang_ms]     kill the driver if one transfer is stuck in it this long
 *   i2c_traffic -S [-b bus]          scan: list the addresses that answer (0x03..0x77)
 *
 * Every period it does one register read (write 1 byte, read 2) at the address.
 * With nothing wired, every transfer NACKs, which still drives the bus and the
 * driver end to end. One line per second: transfers, ok, nack, timeouts,
 * outages, and how long the last outage lasted (driver gone -> reconnected).
 */
#include "i2c_bus.h"
#include "os.h"
#include "ul_shm.h"

#include <getopt.h>
#include <stdbool.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

int main(int argc, char **argv)
{
    const char *path = OS_I2C_DEFAULT_BUS;
    unsigned addr = 0x48, period_us = 1000, timeout_ms = 20, speed = 400000, seconds = 0, hang_ms = 0;
    bool scan = false;
    int opt;
    while ((opt = getopt(argc, argv, "b:a:p:t:s:n:g:Sh")) != -1) {
        switch (opt) {
        case 'b': path = optarg; break;
        case 'a': addr = (unsigned)strtoul(optarg, NULL, 0); break;
        case 'p': period_us = (unsigned)strtoul(optarg, NULL, 0); break;
        case 't': timeout_ms = (unsigned)strtoul(optarg, NULL, 0); break;
        case 's': speed = (unsigned)strtoul(optarg, NULL, 0); break;
        case 'n': seconds = (unsigned)strtoul(optarg, NULL, 0); break;
        case 'g': hang_ms = (unsigned)strtoul(optarg, NULL, 0); break;
        case 'S': scan = true; break;
        default:
            fprintf(stderr, "usage: %s [-b bus] [-a addr] [-p period_us] [-t timeout_ms] [-s speed_hz] [-n seconds] [-g hang_ms]\n",
                    argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    struct i2c_bus b;
    i2c_bus_init(&b, path, speed, (uint64_t)timeout_ms * 1000000ull);
    if (scan) {
        unsigned found = 0;
        printf("i2c_traffic: scanning %s at %u Hz\n", path, speed);
        for (unsigned a = 0x03; a <= 0x77; a++) {
            uint8_t byte;
            enum i2c_result r = i2c_bus_read(&b, a, &byte, 1);
            if (r == I2C_DOWN || r == I2C_TIMEOUT) {
                fprintf(stderr, "i2c_traffic: %s not answering\n", path);
                return 1;
            }
            if (r == I2C_OK) {
                const char *what = a == 0x40 ? "PCA9685 or INA219 (both default here)"
                                 : a >= 0x41 && a <= 0x4F && a != 0x48 ? "INA219 (A0/A1 bridged) or PCA9685 (address pads)"
                                 : a >= 0x48 && a <= 0x4B ? "ADS1115"
                                 : a == 0x68 || a == 0x69 ? "MPU-6050"
                                 : a == 0x70 ? "PCA9685 all-call"
                                 : "";
                printf("  0x%02x  %s\n", a, what);
                found++;
            }
        }
        printf("i2c_traffic: %u device(s)\n", found);
        return 0;
    }
    if (hang_ms && i2c_bus_guard_start(&b, (uint64_t)hang_ms * 1000000ull) != 0) {
        perror("i2c_traffic: guard thread");
        return 1;
    }
    printf("i2c_traffic: %s addr 0x%02x every %u us, %u Hz, timeout %u ms, hang guard %u ms\n", path, addr, period_us,
           speed, timeout_ms, hang_ms);
    fflush(stdout);

    uint64_t start = ul_now_ns(), next_print = start + 1000000000ull;
    uint64_t prev_lost = 0, prev_reconn = 0, prev_hang = 0;
    struct timespec per = { 0, (long)period_us * 1000L };
    while (!g_stop) {
        uint8_t reg = 0, val[2];
        i2c_bus_xfer(&b, addr, &reg, 1, val, 2);
        uint64_t now = ul_now_ns();
        uint64_t hk = atomic_load(&b.hang_kills);
        if (hk != prev_hang) {
            printf("  %7.3f s  HANG: transfer stuck > %u ms, guard killed the driver\n", (now - start) / 1e9, hang_ms);
            fflush(stdout);
            prev_hang = hk;
        }
        if (b.lost != prev_lost) {
            printf("  %7.3f s  driver LOST (%s)\n", (now - start) / 1e9, path);
            fflush(stdout);
            prev_lost = b.lost;
        }
        if (b.reconnects != prev_reconn) {
            printf("  %7.3f s  reconnected after %.1f ms\n", (now - start) / 1e9, b.last_outage_ns / 1e6);
            fflush(stdout);
            prev_reconn = b.reconnects;
        }
        if (now >= next_print) {
            printf("t=%4llus xfers %llu ok %llu nack %llu timeouts %llu outages %llu reconnects %llu hangs %llu %s\n",
                   (unsigned long long)((now - start) / 1000000000ull), (unsigned long long)b.xfers,
                   (unsigned long long)b.ok, (unsigned long long)b.nack, (unsigned long long)b.timeouts,
                   (unsigned long long)b.lost, (unsigned long long)b.reconnects, (unsigned long long)hk, b.fd == -1 ? "[DOWN]" : "");
            fflush(stdout);
            next_print += 1000000000ull;
            if (seconds && now - start >= (uint64_t)seconds * 1000000000ull)
                break;
        }
        nanosleep(&per, NULL);
    }
    i2c_bus_close(&b);
    return 0;
}
