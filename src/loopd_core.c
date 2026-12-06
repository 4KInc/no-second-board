#include "loopd_core.h"
#include "os.h"
#include "ul_status.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct ul_setpoint_shm *g_spt;
static struct ul_views g_views;
static struct os_link g_wd = { UL_WATCHDOG_NAME, -1 };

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
    return LOOPD_NONE;
}

int loopd_core_init(void)
{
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
        return 0;
    }
    if (node == LOOPD_ARM)
        return send_arm();
    return EBADF;
}
