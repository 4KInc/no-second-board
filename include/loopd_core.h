/*
 * loopd's logic, shared by both front ends:
 *   QNX    loopd_qnx.c    resource manager, /dev/loop/{status,setpoint,arm}
 *   Linux  loopd_linux.c  Unix stream socket "sp2k/loopd" (use loopctl)
 *
 *   status    read: one line of JSON with every counter
 *   setpoint  read: current setpoint in degrees; write: new setpoint, 0..180
 *   arm       write anything: ask the watchdog to re-arm
 *   advise    write HOLD or BACKOFF <deg>: the AI advisor's only command path
 *             (loopd_advise.h); read: its counters as JSON
 *
 * Who may do what (one table, enforced by the QNX resource manager's own
 * permission check on open, and by loopd itself on Linux from the socket
 * peer's credentials):
 *   status    0444 root:root          anyone reads
 *   setpoint  0664 root:sp2k-op       anyone reads; root and the operator group write
 *   arm       0200 root:root          root only
 *   advise    0660 root:sp2k-advise   root and the advisor group only
 * A group missing from the group database resolves to root (fail closed).
 *
 * loopd is the only writer of /sp2k_setpoint and never sits in the loop's path.
 */
#ifndef LOOPD_CORE_H
#define LOOPD_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define LOOPD_GROUP_OP     "sp2k-op"
#define LOOPD_GROUP_ADVISE "sp2k-advise"

enum loopd_node { LOOPD_STATUS, LOOPD_SETPOINT, LOOPD_ARM, LOOPD_ADVISE, LOOPD_NODES, LOOPD_NONE = LOOPD_NODES };

extern const char *const loopd_node_names[LOOPD_NODES];
/* owner is always root; mode and group per node (groups resolved by loopd_core_init) */
void loopd_core_access(enum loopd_node node, mode_t *mode, gid_t *gid);
/* The same decision the mode bits give: may (uid, gid, groups) read / write node? */
bool loopd_core_may(enum loopd_node node, bool write, uid_t uid, gid_t gid, const gid_t *groups, int ngroups);

enum loopd_node loopd_node_by_name(const char *name);
/* Create (or reuse) /sp2k_setpoint. 0, or -1 with errno. */
int loopd_core_init(void);
int32_t loopd_core_setpoint_mdeg(void);
/* Text for a read of `node`; returns its length (0 for arm). */
int loopd_core_read(enum loopd_node node, char *buf, size_t size);
/* Apply a write to `node`. Returns 0 or an errno value (EINVAL, ERANGE, EAGAIN,
 * EHOSTDOWN, EBADF). Access is checked by the front end before this. */
int loopd_core_write(enum loopd_node node, const char *text);

#endif
