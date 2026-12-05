/*
 * cpu_test.c -- exercises the CPU collector of stats.c against a fake sysfs
 * tree (built by tools/test_cpu.sh). Prints one line that the script checks.
 */
#include <stdio.h>
#include <glib.h>

#include "stats.h"

int main(void)
{
    SysbarStats *st = sysbar_stats_new(NULL, "/", FALSE);

    sysbar_stats_update(st);
    g_usleep(300 * 1000);        /* short gap: jiffies still move */
    sysbar_stats_update(st);

    g_print("percent=%.1f cores=%u available=%d have_temp=%d temp=%.1f source=%s\n",
            st->cpu.percent,
            st->cpu.cores,
            st->cpu.available ? 1 : 0,
            st->cpu.have_temp ? 1 : 0,
            st->cpu.temp_c,
            st->cpu.temp_source != NULL ? st->cpu.temp_source : "(none)");

    sysbar_stats_free(st);
    return 0;
}
