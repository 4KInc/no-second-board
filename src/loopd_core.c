#include "loopd_core.h"
#include "loopd_advise.h"
#include "os.h"
#include "ul_status.h"

#include <errno.h>
#include <grp.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct ul_setpoint_shm *g_spt;
static struct ul_views g_views;
static struct os_link g_wd = { UL_WATCHDOG_NAME, -1 };
static struct advise_state g_adv;
static gid_t g_gid_op, g_gid_advise;

const char *const loopd_node_names[LOOPD_NODES] = { "status", "setpoint", "arm", "advise" };

static gid_t group_or_root(const char *name)
{
    struct group *g = getgrnam(name);
    if (g)
        return g->gr_gid;
    fprintf(stderr, "loopd: group %s not found: its node is root-only\n", name);
    return 0;
}

void loopd_core_access(enum loopd_node node, mode_t *mode, gid_t *gid)
{
    switch (node) {
    case LOOPD_STATUS:   *mode = 0444; *gid = 0; break;
    case LOOPD_SETPOINT: *mode = 0664; *gid = g_gid_op; break;
    case LOOPD_ARM:      *mode = 0200; *gid = 0; break;
    case LOOPD_ADVISE:   *mode = 0660; *gid = g_gid_advise; break;
    default:             *mode = 0; *gid = 0; break;
    }
}

bool loopd_core_may(enum loopd_node node, bool write, uid_t uid, gid_t gid, const gid_t *groups, int ngroups)
{
    mode_t mode;
    gid_t ngid;
    loopd_core_access(node, &mode, &ngid);
    if (node >= LOOPD_NODES)
        return false;
    if (uid == 0)
        return true; /* root, the owner */
    bool member = gid == ngid;
    for (int i = 0; i < ngroups && !member; i++)
        member = groups[i] == ngid;
    mode_t bit = write ? (member ? 0020 : 0002) : (member ? 0040 : 0004);
    return (mode & bit) != 0;
}

static void spt_init(void *p)
{
    struct ul_setpoint_shm *s = p;
    atomic_store(&s->setpoint_mdeg, UL_SETPOINT_DEFAULT);
}

enum loopd_node loopd_node_by_name(const char *name)
{
    if (strcmp(name, "status") == 0)
        return LOOPD_STATUS;
    if (strcmp(name, "setpoint") == 0)
        return LOOPD_SETPOINT;
    if (strcmp(name, "arm") == 0)
        return LOOPD_ARM;
    if (strcmp(name, "advise") == 0)
        return LOOPD_ADVISE;
    return LOOPD_NONE;
}

int loopd_core_init(void)
{
    g_gid_op = group_or_root(LOOPD_GROUP_OP);
    g_gid_advise = group_or_root(LOOPD_GROUP_ADVISE);
    advise_init(&g_adv, ul_now_ns());
    g_spt = ul_shm_create(UL_SHM_SETPOINT, sizeof(*g_spt), spt_init);
    return g_spt ? 0 : -1;
}

int32_t loopd_core_setpoint_mdeg(void) { return atomic_load(&g_spt->setpoint_mdeg); }

int loopd_core_read(enum loopd_node node, char *buf, size_t size)
{
    int len = 0;
    if (node == LOOPD_STATUS) {
        ul_views_attach(&g_views);
        struct ul_snapshot s;
        ul_snapshot_take(&g_views, &s);
        len = ul_snapshot_json(&s, buf, size);
    } else if (node == LOOPD_SETPOINT) {
        int32_t m = atomic_load(&g_spt->setpoint_mdeg);
        len = snprintf(buf, size, "%d.%03d\n", m / 1000, m % 1000);
    } else if (node == LOOPD_ADVISE) {
        len = advise_json(&g_adv, buf, size);
    } else if (size) {
        buf[0] = '\0'; /* arm reads as empty */
    }
    if (len < 0)
        len = 0;
    if (size && (size_t)len >= size)
        len = (int)size - 1;
    return len;
}

static int send_arm(void)
{
    if (g_wd.fd == -1)
        os_link_open(&g_wd, UL_WATCHDOG_NAME);
    if (g_wd.fd == -1)
        return EHOSTDOWN;
    if (os_link_send(&g_wd, UL_PULSE_ARM, 0) != 0) {
        os_link_close(&g_wd); /* watchdog restarted: reconnect once */
        if (os_link_open(&g_wd, UL_WATCHDOG_NAME) != 0 || os_link_send(&g_wd, UL_PULSE_ARM, 0) != 0)
            return EHOSTDOWN;
    }
    return 0;
}

int loopd_core_write(enum loopd_node node, const char *text)
{
    if (node == LOOPD_SETPOINT) {
        char *end;
        double deg = strtod(text, &end);
        if (end == text || !isfinite(deg) || deg < UL_SERVO_MIN_MDEG / 1000.0 || deg > UL_SERVO_MAX_MDEG / 1000.0)
            return EINVAL;
        atomic_store(&g_spt->setpoint_mdeg, (int32_t)lround(deg * 1000.0));
        advise_operator_setpoint(&g_adv);
        return 0;
    }
    if (node == LOOPD_ADVISE) {
        ul_views_attach(&g_views);
        struct advise_joint j = { 0 };
        uint64_t now = ul_now_ns();
        j.have_ref = g_views.cmd && atomic_load(&g_views.cmd->hdr.pid) > 0;
        j.ref_mdeg = j.have_ref ? atomic_load(&g_views.cmd->ref_mdeg) : 0;
        struct ul_sample smp;
        if (g_views.smp && ul_sample_read(&g_views.smp->sample, &smp, 8) && now >= smp.t_ns &&
            now - smp.t_ns < ADVISE_POS_MAX_AGE_NS) {
            j.have_pos = true;
            j.pos_mdeg = smp.pos_mdeg;
        }
        int32_t sp = atomic_load(&g_spt->setpoint_mdeg), n = sp;
        int e = advise_apply(&g_adv, text, now, sp, &j, &n);
        if (e == 0) {
            atomic_store(&g_spt->setpoint_mdeg, n);
            printf("loopd: advice %.*s -> setpoint %d mdeg\n", (int)strcspn(text, "\n"), text, n);
            fflush(stdout);
        }
        return e;
    }
    if (node == LOOPD_ARM)
        return send_arm();
    return EBADF;
}
