/*
 * ulstat: print the stack's counters (read-only view of the shared objects,
 * independent of loopd, so it still works while loopd is being crashed).
 *   ulstat         live view, one line a second, until Ctrl-C
 *   ulstat -1      one line and exit
 *   ulstat -j      one line of JSON and exit
 */
#include "ul_status.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    bool once = argc > 1 && strcmp(argv[1], "-1") == 0;
    bool json = argc > 1 && strcmp(argv[1], "-j") == 0;
    struct ul_views v = { 0 };
    ul_views_attach(&v);
    if (!v.cmd && !v.smp && !v.sup && !v.spt) {
        fprintf(stderr, "ulstat: no shared objects (is the stack running?)\n");
        return 1;
    }
    char line[1024];
    for (;;) {
        ul_views_attach(&v); /* pick up objects created since */
        struct ul_snapshot s;
        ul_snapshot_take(&v, &s);
        if (json)
            ul_snapshot_json(&s, line, sizeof(line));
        else
            ul_snapshot_line(&s, line, sizeof(line));
        fputs(line, stdout);
        fflush(stdout);
        if (once || json)
            return 0;
        sleep(1);
    }
}
