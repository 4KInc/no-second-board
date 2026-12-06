/*
 * loopctl: talk to loopd the same way on QNX and Linux.
 *
 *   loopctl status          JSON line with every counter
 *   loopctl setpoint        current setpoint in degrees
 *   loopctl setpoint 45     new setpoint (0..180)
 *   loopctl arm             ask the watchdog to re-arm
 *   loopctl advise          the advise node's counters
 *   loopctl advise HOLD     advice (also "BACKOFF -3"); see loopd_advise.h
 *
 * On QNX this reads and writes /dev/loop/...; on Linux it uses loopd's socket.
 */
#include "os.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3 || (strcmp(argv[1], "status") && strcmp(argv[1], "setpoint") && strcmp(argv[1], "arm") &&
                                        strcmp(argv[1], "advise"))) {
        fprintf(stderr, "usage: %s status | setpoint [deg] | arm | advise [HOLD | \"BACKOFF <deg>\"]\n", argv[0]);
        return 2;
    }
    const char *write_text = argc == 3 ? argv[2] : (strcmp(argv[1], "arm") == 0 ? "1" : NULL);
    char out[1200];
    int rc = os_loopd_call(argv[1], write_text, out, sizeof(out));
    if (rc != 0) {
        fprintf(stderr, "loopctl: %s: %s\n", argv[1], strerror(rc));
        return 1;
    }
    fputs(out, stdout);
    return 0;
}
