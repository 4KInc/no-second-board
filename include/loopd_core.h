/*
 * loopd's logic, shared by both front ends:
 *   QNX    loopd_qnx.c    resource manager, /dev/loop/{status,setpoint,arm}
 *   Linux  loopd_linux.c  Unix stream socket "sp2k/loopd" (use loopctl)
 *
 *   status    read: one line of JSON with every counter
 *   setpoint  read: current setpoint in degrees; write: new setpoint, 0..180
 *   arm       write anything: ask the watchdog to re-arm
 *
 * loopd is the only writer of /sp2k_setpoint and never sits in the loop's path.
 */
#ifndef LOOPD_CORE_H
#define LOOPD_CORE_H

#include <stddef.h>
#include <stdint.h>

enum loopd_node { LOOPD_STATUS, LOOPD_SETPOINT, LOOPD_ARM, LOOPD_NONE };

enum loopd_node loopd_node_by_name(const char *name);
/* Create (or reuse) /sp2k_setpoint. 0, or -1 with errno. */
int loopd_core_init(void);
int32_t loopd_core_setpoint_mdeg(void);
/* Text for a read of `node`; returns its length (0 for arm). */
int loopd_core_read(enum loopd_node node, char *buf, size_t size);
/* Apply a write to `node`. Returns 0 or an errno value (EINVAL, EHOSTDOWN, EBADF). */
int loopd_core_write(enum loopd_node node, const char *text);

#endif
