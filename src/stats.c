/*
 * stats.c -- data collection for sysbar-indicator.
 *
 * Sources (all read-only, no privileges required):
 *   network  /proc/net/dev + /proc/net/route
 *   memory   /proc/meminfo
 *   cpu      /proc/stat (+ /sys/class/hwmon, /sys/class/thermal for °C)
 *   gpu      NVML (optional, build time) -> nvidia-smi -> amdgpu -> i915/Xe
 *   power    RAPL (/sys/class/powercap/<zone>/energy_uj) + GPU power
 *            -> battery (/sys/class/power_supply/BAT*)
 *   storage  statvfs(2)
 *
 * Every reader degrades gracefully and never aborts the process.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "stats.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

#ifdef HAVE_NVML
#include <nvml.h>
#endif

/* ------------------------------------------------------------------------ */
/* Diagnostics                                                              */
/* ------------------------------------------------------------------------ */

/* Print to stderr when --debug / SYSBAR_DEBUG=1 is active. */
static void sdbg(const SysbarStats *st, const char *fmt, ...)
{
    va_list ap;

    if (st == NULL || !st->debug)
        return;

    fputs("[sysbar] ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* ------------------------------------------------------------------------ */
/* Small file helpers                                                       */
/* ------------------------------------------------------------------------ */

/* Read up to buflen-1 bytes of `path` into `buf`, NUL terminated.
 * Returns FALSE when the file cannot be opened. */
static gboolean read_file(const gchar *path, gchar *buf, gsize buflen)
{
    FILE   *fp;
    size_t  n;

    if (path == NULL || buf == NULL || buflen < 2)
        return FALSE;

    fp = fopen(path, "r");
    if (fp == NULL)
        return FALSE;

    n = fread(buf, 1, buflen - 1, fp);
    fclose(fp);
    buf[n] = '\0';
    return TRUE;
}

/* Read a whole (small) file into a newly allocated string, or NULL. */
static gchar *slurp_file(const gchar *path)
{
    FILE    *fp;
    GString *s;
    gchar    chunk[4096];
    size_t   n;

    fp = fopen(path, "r");
    if (fp == NULL)
        return NULL;

    s = g_string_new(NULL);
    while ((n = fread(chunk, 1, sizeof chunk, fp)) > 0)
        g_string_append_len(s, chunk, (gssize) n);
    fclose(fp);

    return g_string_free(s, FALSE);
}

/* Read a file containing a single unsigned integer (sysfs style). */
static gboolean read_u64(const gchar *path, guint64 *out)
{
    gchar              buf[64];
    gchar             *end = NULL;
    unsigned long long v;

    if (!read_file(path, buf, sizeof buf))
        return FALSE;

    errno = 0;
    v = strtoull(buf, &end, 10);
    if (errno != 0 || end == buf)
        return FALSE;

    *out = (guint64) v;
    return TRUE;
}

/* Read a small text file and strip trailing whitespace/newline. */
static gboolean read_text(const gchar *path, gchar *buf, gsize buflen)
{
    gsize len;

    if (!read_file(path, buf, buflen))
        return FALSE;

    len = strlen(buf);
    while (len > 0 && g_ascii_isspace(buf[len - 1]))
        buf[--len] = '\0';

    return TRUE;
}

/* TRUE when `name` is "card" followed by digits only ("card0", "card12"). */
static gboolean is_card_name(const gchar *name)
{
    const gchar *p;

    if (!g_str_has_prefix(name, "card"))
        return FALSE;

    for (p = name + 4; *p != '\0'; p++) {
        if (!g_ascii_isdigit(*p))
            return FALSE;
    }

    return p != name + 4;
}

/* ------------------------------------------------------------------------ */
/* Formatting helpers                                                       */
/* ------------------------------------------------------------------------ */

const gchar *sysbar_fmt_rate(double bps, gboolean compact, gchar *buf, gsize buflen)
{
    static const gchar *const units[] = { "B", "K", "M", "G", "T" };
    double v;
    guint  u = 0;

    v = (bps > 0.0) ? bps : 0.0;          /* also neutralises NaN */

    while (v >= 1000.0 && u < 4) {
        v /= 1000.0;
        u++;
    }

    if (compact) {
        if (u == 0)
            g_snprintf(buf, buflen, "%.0fB", v);
        else if (v < 10.0)
            g_snprintf(buf, buflen, "%.1f%s", v, units[u]);
        else
            g_snprintf(buf, buflen, "%.0f%s", v, units[u]);
    } else {
        if (u == 0)
            g_snprintf(buf, buflen, "%.0f B/s", v);
        else if (v < 10.0)
            g_snprintf(buf, buflen, "%.1f %sB/s", v, units[u]);
        else
            g_snprintf(buf, buflen, "%.0f %sB/s", v, units[u]);
    }

    return buf;
}

const gchar *sysbar_fmt_gb(guint64 bytes, gchar *buf, gsize buflen)
{
    double gib = (double) bytes / SYSBAR_GIB;

    if (gib >= 10.0)
        g_snprintf(buf, buflen, "%.0f", gib);
    else if (gib > 0.0)
        g_snprintf(buf, buflen, "%.1f", gib);
    else
        g_snprintf(buf, buflen, "0");

    return buf;
}

/* Size in GiB or TiB *with* its unit for the compact label: "465G", "0.5T",
 * "2.2T". `tib` selects the unit; one decimal below 10, integer above. */
const gchar *sysbar_fmt_size(guint64 bytes, gboolean tib, gchar *buf, gsize buflen)
{
    double       v = (double) bytes / SYSBAR_GIB;
    const gchar *u = "G";

    if (tib) {
        v /= 1024.0;
        u = "T";
    }

    if (v >= 10.0)
        g_snprintf(buf, buflen, "%.0f%s", v, u);
    else if (v > 0.0)
        g_snprintf(buf, buflen, "%.1f%s", v, u);
    else
        g_snprintf(buf, buflen, "0%s", u);

    return buf;
}

const gchar *sysbar_fmt_watts(double watts, gboolean approximate, gchar *buf, gsize buflen)
{
    double v = (watts > 0.0) ? watts : 0.0;

    if (approximate)
        g_snprintf(buf, buflen, "~%.0fW", v);
    else if (v < 10.0)
        g_snprintf(buf, buflen, "%.1fW", v);
    else
        g_snprintf(buf, buflen, "%.0fW", v);

    return buf;
}

/* ------------------------------------------------------------------------ */
/* Network                                                                  */
/* ------------------------------------------------------------------------ */

/* Read /proc/net/dev. With `iface` != NULL, return that interface's counters;
 * with `iface` == NULL, return the sum over every non-loopback interface.
 * Missing interface / missing file -> FALSE. */
static gboolean net_read_dev(const gchar *iface, guint64 *rx_out, guint64 *tx_out)
{
    gchar   *contents;
    gchar  **lines;
    guint64  sum_rx = 0;
    guint64  sum_tx = 0;
    gboolean matched = FALSE;
    gboolean aggregate = (iface == NULL);
    gint     i;

    contents = slurp_file("/proc/net/dev");
    if (contents == NULL)
        return FALSE;

    lines = g_strsplit(contents, "\n", -1);

    for (i = 0; lines[i] != NULL; i++) {
        gchar  *line;
        gchar  *colon;
        gchar  *name;
        gchar  *save = NULL;
        gchar  *tok;
        guint64 rx = 0;
        guint64 tx = 0;
        guint   idx = 0;

        line = g_strstrip(lines[i]);
        if (*line == '\0')
            continue;

        colon = strchr(line, ':');
        if (colon == NULL)
            continue;

        *colon = '\0';
        name = g_strstrip(line);
        if (*name == '\0' || strchr(name, '|') != NULL)
            continue;

        if (aggregate) {
            if (g_strcmp0(name, "lo") == 0)
                continue;
        } else if (g_strcmp0(name, iface) != 0) {
            continue;
        }

        /* Receive bytes are field 0, Transmit bytes are field 8. */
        tok = strtok_r(colon + 1, " \t\r\n", &save);
        while (tok != NULL) {
            if (idx == 0)
                rx = (guint64) strtoull(tok, NULL, 10);
            else if (idx == 8)
                tx = (guint64) strtoull(tok, NULL, 10);
            idx++;
            tok = strtok_r(NULL, " \t\r\n", &save);
        }

        sum_rx += rx;
        sum_tx += tx;
        matched = TRUE;

        if (!aggregate)
            break;
    }

    g_strfreev(lines);
    g_free(contents);

    if (!matched)
        return FALSE;

    *rx_out = sum_rx;
    *tx_out = sum_tx;
    return TRUE;
}

/* First non-loopback interface found in /proc/net/dev, or NULL. */
static gchar *net_pick_iface(void)
{
    gchar   *contents;
    gchar  **lines;
    gchar   *result = NULL;
    gint     i;

    contents = slurp_file("/proc/net/dev");
    if (contents == NULL)
        return NULL;

    lines = g_strsplit(contents, "\n", -1);

    for (i = 0; lines[i] != NULL; i++) {
        gchar *line;
        gchar *colon;
        gchar *name;

        line = g_strstrip(lines[i]);
        if (*line == '\0')
            continue;

        colon = strchr(line, ':');
        if (colon == NULL)
            continue;

        *colon = '\0';
        name = g_strstrip(line);
        if (*name == '\0' || strchr(name, '|') != NULL)
            continue;
        if (g_strcmp0(name, "lo") == 0)
            continue;

        result = g_strdup(name);
        break;
    }

    g_strfreev(lines);
    g_free(contents);
    return result;
}

/* Interface owning the default route with the lowest metric, or NULL. */
static gchar *net_default_iface(void)
{
    gchar   *contents;
    gchar  **lines;
    gchar   *best = NULL;
    guint64  best_metric = G_MAXUINT64;
    gint     i;

    contents = slurp_file("/proc/net/route");
    if (contents == NULL)
        return NULL;

    lines = g_strsplit(contents, "\n", -1);

    for (i = 0; lines[i] != NULL; i++) {
        gchar  *fields[11];
        gint    nf = 0;
        gchar  *save = NULL;
        gchar  *tok;
        gulong  flags;
        guint64 metric;

        tok = strtok_r(lines[i], " \t", &save);
        while (tok != NULL && nf < 11) {
            fields[nf++] = tok;
            tok = strtok_r(NULL, " \t", &save);
        }
        if (nf < 8)
            continue;

        if (g_strcmp0(fields[1], "00000000") != 0)   /* Destination = default */
            continue;

        flags = strtoul(fields[3], NULL, 16);
        if ((flags & 0x0001UL) == 0)                 /* RTF_UP */
            continue;

        metric = (guint64) strtoull(fields[6], NULL, 10);
        if (metric < best_metric) {
            g_free(best);
            best = g_strdup(fields[0]);
            best_metric = metric;
        }
    }

    g_strfreev(lines);
    g_free(contents);
    return best;
}

static void update_net(SysbarStats *st)
{
    guint64  rx = 0;
    guint64  tx = 0;
    gboolean ok = FALSE;
    gboolean aggregate = FALSE;
    gchar   *chosen = NULL;
    gint64   now_us;
    gchar   *hint;

    hint = (st->iface_hint != NULL && *st->iface_hint != '\0') ? st->iface_hint : NULL;

    /* 1) explicitly configured interface (or "all"). */
    if (hint != NULL && g_ascii_strcasecmp(hint, "auto") != 0) {
        if (g_ascii_strcasecmp(hint, "all") == 0) {
            if (net_read_dev(NULL, &rx, &tx)) {
                ok = TRUE;
                aggregate = TRUE;
                chosen = g_strdup("ALL");
            }
        } else if (net_read_dev(hint, &rx, &tx)) {
            ok = TRUE;
            chosen = g_strdup(hint);
        } else {
            sdbg(st, "configured interface '%s' is absent from /proc/net/dev", hint);
        }
    }

    /* 2) interface used on the previous tick (survives route changes). */
    if (!ok && st->net.iface != NULL &&
        g_ascii_strcasecmp(st->net.iface, "ALL") != 0 &&
        net_read_dev(st->net.iface, &rx, &tx)) {
        ok = TRUE;
        chosen = g_strdup(st->net.iface);
    }

    /* 3) interface carrying the default route. */
    if (!ok) {
        gchar *def = net_default_iface();

        if (def != NULL && net_read_dev(def, &rx, &tx)) {
            ok = TRUE;
            chosen = g_strdup(def);
        } else if (def != NULL) {
            sdbg(st, "default-route interface '%s' has no counter", def);
        }
        g_free(def);
    }

    /* 4) first non-loopback interface. */
    if (!ok) {
        gchar *first = net_pick_iface();

        if (first != NULL && net_read_dev(first, &rx, &tx)) {
            ok = TRUE;
            chosen = g_strdup(first);
        }
        g_free(first);
    }

    /* 5) last resort: sum of every non-loopback interface. */
    if (!ok && net_read_dev(NULL, &rx, &tx)) {
        ok = TRUE;
        aggregate = TRUE;
        chosen = g_strdup("ALL");
    }

    if (!ok) {
        sdbg(st, "no usable network counters");
        st->net.have_rate = FALSE;
        st->net.rx_bps = 0.0;
        st->net.tx_bps = 0.0;
        g_free(st->net.iface);
        st->net.iface = NULL;
        st->have_prev_net = FALSE;
        return;
    }

    /* A different interface means the old baseline is meaningless. */
    if (g_strcmp0(st->net.iface, chosen) != 0)
        st->have_prev_net = FALSE;

    g_free(st->net.iface);
    st->net.iface = chosen;
    st->net.aggregated = aggregate;

    now_us = g_get_monotonic_time();

    if (st->have_prev_net) {
        gint64 dt_us = now_us - st->prev_net_us;

        if (dt_us > 0) {
            /* Clamp counter resets / wraps to zero instead of going negative. */
            guint64 drx = (rx >= st->prev_rx) ? (rx - st->prev_rx) : 0;
            guint64 dtx = (tx >= st->prev_tx) ? (tx - st->prev_tx) : 0;
            double  dt = (double) dt_us / 1e6;

            st->net.rx_bps = (double) drx / dt;
            st->net.tx_bps = (double) dtx / dt;
            st->net.have_rate = TRUE;
        }
    } else {
        st->net.have_rate = FALSE;   /* first sample -> "--" */
    }

    st->prev_rx = rx;
    st->prev_tx = tx;
    st->prev_net_us = now_us;
    st->have_prev_net = TRUE;
}

/* ------------------------------------------------------------------------ */
/* Memory                                                                   */
/* ------------------------------------------------------------------------ */

static void update_mem(SysbarStats *st)
{
    enum { M_TOTAL = 0, M_FREE, M_AVAIL, M_BUFFERS, M_CACHED, M_COUNT };
    static const gchar *const keys[M_COUNT] = {
        "MemTotal:", "MemFree:", "MemAvailable:", "Buffers:", "Cached:"
    };

    gchar   *contents;
    gchar  **lines;
    guint64  val[M_COUNT] = { 0, 0, 0, 0, 0 };
    guint    k;
    gint     i;
    guint64  used;
    guint64  available;

    contents = slurp_file("/proc/meminfo");
    if (contents == NULL) {
        sdbg(st, "cannot read /proc/meminfo");
        st->mem.available = FALSE;
        return;
    }

    lines = g_strsplit(contents, "\n", -1);

    for (i = 0; lines[i] != NULL; i++) {
        for (k = 0; k < (guint) M_COUNT; k++) {
            if (val[k] == 0 && g_str_has_prefix(lines[i], keys[k]))
                val[k] = (guint64) strtoull(lines[i] + strlen(keys[k]), NULL, 10);
        }
    }

    g_strfreev(lines);
    g_free(contents);

    if (val[M_TOTAL] == 0) {
        sdbg(st, "/proc/meminfo has no MemTotal");
        st->mem.available = FALSE;
        return;
    }

    /* Prefer MemAvailable (Linux >= 3.14), otherwise approximate it. */
    available = val[M_AVAIL];
    if (available == 0)
        available = val[M_FREE] + val[M_BUFFERS] + val[M_CACHED];
    if (available > val[M_TOTAL])
        available = val[M_TOTAL];

    used = val[M_TOTAL] - available;

    st->mem.available = TRUE;
    st->mem.total_kb = val[M_TOTAL];
    st->mem.used_kb = used;
    st->mem.avail_kb = available;
    st->mem.percent = (double) used * 100.0 / (double) val[M_TOTAL];
}

/* ------------------------------------------------------------------------ */
/* CPU utilisation (/proc/stat) + temperature (hwmon / thermal zones)        */
/* ------------------------------------------------------------------------ */

/* Read a millidegree sysfs file. Rejects the "sensor not fitted" values some
 * drivers expose (0 or something absurd) so we never show 0 °C or 4 000 °C. */
static gboolean read_temp_c(const gchar *path, double *out)
{
    guint64 milli;
    double  celsius;

    if (!read_u64(path, &milli))
        return FALSE;

    celsius = (double) milli / 1000.0;
    if (celsius < 1.0 || celsius > 200.0)
        return FALSE;

    *out = celsius;
    return TRUE;
}

/* hwmon drivers that expose the CPU package/die temperature itself:
 * coretemp (Intel), k10temp/zenpower (AMD), k8temp (old AMD), and the generic
 * cpu_thermal/soc_thermal used by ARM SoCs. */
static gboolean hwmon_is_cpu(const gchar *name)
{
    static const gchar *const drivers[] = {
        "coretemp", "k10temp", "zenpower", "k8temp", "cpu_thermal", "soc_thermal"
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS(drivers); i++) {
        if (g_ascii_strcasecmp(name, drivers[i]) == 0)
            return TRUE;
    }

    return FALSE;
}

/* Hottest temp*_input of every CPU hwmon driver (x86 desktops and laptops).
 * On success sets *temp_c and *source, which the caller must g_free(). */
static gboolean cpu_temp_hwmon(double *temp_c, gchar **source)
{
    GDir        *dir;
    const gchar *entry;
    gboolean     found = FALSE;
    double       best = 0.0;
    gchar       *best_src = NULL;

    dir = g_dir_open(SYSBAR_HWMON_DIR, 0, NULL);
    if (dir == NULL)
        return FALSE;

    while ((entry = g_dir_read_name(dir)) != NULL) {
        gchar *base;
        gchar *name_path;
        gchar  name[64];
        gint   idx;

        base = g_build_filename(SYSBAR_HWMON_DIR, entry, NULL);
        name_path = g_build_filename(base, "name", NULL);

        if (!read_text(name_path, name, sizeof name)) {
            g_free(name_path);
            g_free(base);
            continue;
        }
        g_free(name_path);

        if (hwmon_is_cpu(name)) {
            for (idx = 1; idx <= 32; idx++) {
                gchar *temp_path = g_strdup_printf("%s/temp%d_input", base, idx);
                double celsius;

                if (read_temp_c(temp_path, &celsius) && (!found || celsius > best)) {
                    gchar *label_path = g_strdup_printf("%s/temp%d_label", base, idx);
                    gchar  label[64];

                    best = celsius;
                    found = TRUE;

                    g_free(best_src);
                    if (read_text(label_path, label, sizeof label))
                        best_src = g_strdup_printf("%s %s", name, label);
                    else
                        best_src = g_strdup_printf("%s/temp%d", name, idx);

                    g_free(label_path);
                }

                g_free(temp_path);
            }
        }

        g_free(base);
    }

    g_dir_close(dir);

    if (!found) {
        g_free(best_src);
        return FALSE;
    }

    *temp_c = best;
    *source = best_src;
    return TRUE;
}

/* thermal_zone "type" strings that describe the CPU/SoC die, and the ones that
 * describe something else (battery, charger, modem, display, ...). */
static gboolean thermal_type_is_cpu(const gchar *type)
{
    static const gchar *const wanted[] = {
        "cpu", "soc", "tsens", "apc", "cluster", "core", "x86_pkg_temp", "pkg_temp"
    };
    static const gchar *const unwanted[] = {
        "battery", "ibat", "vbat", "chg", "charger", "usb", "xo", "quiet",
        "skin", "gpu", "modem", "wifi", "disp", "cam", "flash"
    };
    gchar   *lower;
    gboolean wanted_hit = FALSE;
    gboolean unwanted_hit = FALSE;
    guint    i;

    lower = g_ascii_strdown(type, -1);

    for (i = 0; i < G_N_ELEMENTS(wanted) && !wanted_hit; i++) {
        if (strstr(lower, wanted[i]) != NULL)
            wanted_hit = TRUE;
    }
    for (i = 0; i < G_N_ELEMENTS(unwanted) && !unwanted_hit; i++) {
        if (strstr(lower, unwanted[i]) != NULL)
            unwanted_hit = TRUE;
    }

    g_free(lower);

    return wanted_hit && !unwanted_hit;
}

/* Fallback: hottest thermal_zone whose type mentions the CPU/SoC. Used on ARM
 * boards and on hardware without a CPU hwmon driver. */
static gboolean cpu_temp_thermal(double *temp_c, gchar **source)
{
    GDir        *dir;
    const gchar *entry;
    gboolean     found = FALSE;
    double       best = 0.0;
    gchar       *best_src = NULL;

    dir = g_dir_open(SYSBAR_THERMAL_DIR, 0, NULL);
    if (dir == NULL)
        return FALSE;

    while ((entry = g_dir_read_name(dir)) != NULL) {
        gchar *base;
        gchar *type_path;
        gchar *temp_path;
        gchar  type[64];
        double celsius;

        if (!g_str_has_prefix(entry, "thermal_zone"))
            continue;

        base = g_build_filename(SYSBAR_THERMAL_DIR, entry, NULL);
        type_path = g_build_filename(base, "type", NULL);
        temp_path = g_build_filename(base, "temp", NULL);

        if (read_text(type_path, type, sizeof type) &&
            thermal_type_is_cpu(type) &&
            read_temp_c(temp_path, &celsius) &&
            (!found || celsius > best)) {
            best = celsius;
            found = TRUE;
            g_free(best_src);
            best_src = g_strdup_printf("%s (%s)", entry, type);
        }

        g_free(type_path);
        g_free(temp_path);
        g_free(base);
    }

    g_dir_close(dir);

    if (!found) {
        g_free(best_src);
        return FALSE;
    }

    *temp_c = best;
    *source = best_src;
    return TRUE;
}

/* Busy/total jiffies of the aggregate "cpu" line, plus the number of per-CPU
 * lines (i.e. the core count the kernel reports). */
static gboolean cpu_read_stat(guint64 *busy, guint64 *total, guint *cores)
{
    gchar   *contents;
    gchar  **lines;
    gboolean got = FALSE;
    guint    count = 0;
    gint     i;

    contents = slurp_file("/proc/stat");
    if (contents == NULL)
        return FALSE;

    lines = g_strsplit(contents, "\n", -1);

    for (i = 0; lines[i] != NULL; i++) {
        const gchar *line = lines[i];

        if (!got && g_str_has_prefix(line, "cpu ")) {
            gchar  **fields = g_strsplit_set(line, " \t", -1);
            guint64  sum = 0;
            guint64  idle = 0;
            guint    numbers = 0;
            guint    k;

            /* user nice system idle iowait irq softirq steal ... */
            for (k = 1; fields[k] != NULL; k++) {
                guint64 value;

                if (*fields[k] == '\0')
                    continue;
                if (!g_ascii_string_to_unsigned(fields[k], 10, 0, G_MAXUINT64,
                                                &value, NULL))
                    break;

                sum += value;
                numbers++;
                if (numbers == 4 || numbers == 5)   /* idle + iowait */
                    idle += value;
            }

            if (numbers >= 4 && sum > 0) {
                *busy = sum - idle;
                *total = sum;
                got = TRUE;
            }

            g_strfreev(fields);
        } else if (g_str_has_prefix(line, "cpu") && g_ascii_isdigit(line[3])) {
            count++;
        }
    }

    g_strfreev(lines);
    g_free(contents);

    if (cores != NULL)
        *cores = count;

    return got;
}

static void update_cpu(SysbarStats *st)
{
    guint64  busy = 0;
    guint64  total = 0;
    guint    cores = 0;
    gboolean have_stat;
    double   celsius = 0.0;
    gchar   *source = NULL;

    have_stat = cpu_read_stat(&busy, &total, &cores);
    st->cpu.cores = cores;

    if (have_stat && st->have_prev_cpu && total > st->prev_cpu_total) {
        guint64 delta_total = total - st->prev_cpu_total;
        guint64 delta_busy = (busy > st->prev_cpu_busy) ? busy - st->prev_cpu_busy : 0;
        double  percent = (double) delta_busy * 100.0 / (double) delta_total;

        st->cpu.percent = (percent > 100.0) ? 100.0 : percent;
        st->cpu.available = TRUE;
    } else {
        /* First sample (or a counter reset): no meaningful delta yet. */
        st->cpu.percent = 0.0;
        st->cpu.available = FALSE;
    }

    if (have_stat) {
        st->have_prev_cpu = TRUE;
        st->prev_cpu_busy = busy;
        st->prev_cpu_total = total;
    }

    /* Temperature is independent of the delta: hwmon first (coretemp/k10temp on
     * x86), thermal zones as the fallback. */
    g_free(st->cpu.temp_source);
    st->cpu.temp_source = NULL;
    st->cpu.have_temp = FALSE;
    st->cpu.temp_c = 0.0;

    if (cpu_temp_hwmon(&celsius, &source) || cpu_temp_thermal(&celsius, &source)) {
        st->cpu.have_temp = TRUE;
        st->cpu.temp_c = celsius;
        st->cpu.temp_source = source;
    }

    if (st->cpu.available)
        sdbg(st, "cpu %.1f%% (%u cores), temp %.1f C (%s)", st->cpu.percent,
             st->cpu.cores,
             st->cpu.have_temp ? st->cpu.temp_c : 0.0,
             st->cpu.temp_source != NULL ? st->cpu.temp_source : "N/A");
    else
        sdbg(st, "cpu: no delta yet (temp %s)",
             st->cpu.have_temp ? "available" : "N/A");
}

/* ------------------------------------------------------------------------ */
/* GPU                                                                      */
/* ------------------------------------------------------------------------ */

typedef struct {
    gboolean     have_util;
    double       util;      /* averaged across GPUs, 0..100            */
    gboolean     have_watts;
    double       watts;     /* summed across GPUs (total draw)         */
    guint        count;     /* number of GPUs this sample covers       */
    const gchar *source;    /* static string describing the winning source */
} GpuSample;

#ifdef HAVE_NVML
/* Query every GPU through NVML. Initialisation is attempted exactly once; no
 * nvmlShutdown() is called because the kernel reclaims everything at exit.
 * Utilisation is averaged and power summed across all devices. */
static gboolean gpu_via_nvml(SysbarStats *st, GpuSample *out)
{
    static gboolean tried = FALSE;
    static gboolean usable = FALSE;

    nvmlReturn_t   rc;
    unsigned int   count = 0;
    unsigned int   i;
    guint64        util_sum = 0;    /* sum of gpu percentages            */
    guint64        mwatts_sum = 0;  /* sum of power usage in milliwatts   */
    guint          n_util = 0;
    guint          n_watts = 0;

    if (!tried) {
        tried = TRUE;

        rc = nvmlInit_v2();
        if (rc != NVML_SUCCESS) {
            sdbg(st, "nvmlInit_v2() failed (rc=%d)", (int) rc);
        } else {
            usable = TRUE;
        }
    }

    if (!usable)
        return FALSE;

    if (nvmlDeviceGetCount_v2(&count) != NVML_SUCCESS || count == 0)
        return FALSE;

    for (i = 0; i < count; i++) {
        nvmlDevice_t      device;
        nvmlUtilization_t util;
        unsigned int      milliwatts = 0;

        if (nvmlDeviceGetHandleByIndex_v2(i, &device) != NVML_SUCCESS)
            continue;

        if (nvmlDeviceGetUtilizationRates(device, &util) == NVML_SUCCESS) {
            util_sum += util.gpu;
            n_util++;
        }

        if (nvmlDeviceGetPowerUsage(device, &milliwatts) == NVML_SUCCESS) {
            mwatts_sum += milliwatts;
            n_watts++;
        }
    }

    if (n_util == 0 && n_watts == 0)
        return FALSE;

    out->count = MAX(n_util, n_watts);

    if (n_util > 0) {
        out->have_util = TRUE;
        out->util = (double) util_sum / (double) n_util;
    }

    if (n_watts > 0) {
        out->have_watts = TRUE;
        out->watts = (double) mwatts_sum / 1000.0;   /* mW -> W */
    }

    out->source = "NVML";
    return TRUE;
}
#endif /* HAVE_NVML */

/* nvidia-smi fallback. Both queries are combined into a single child process
 * so the main loop is blocked at most once per tick (~50-100 ms on a busy
 * driver). A missing/broken binary is retried only every SMI_RETRY_TICKS. */
#define SMI_CMD \
    "nvidia-smi --query-gpu=utilization.gpu,power.draw --format=csv,noheader,nounits 2>/dev/null"
#define SMI_RETRY_TICKS 60

static gboolean gpu_via_nvidia_smi(SysbarStats *st, GpuSample *out)
{
    FILE    *fp;
    gchar    line[256];
    gboolean got = FALSE;
    gint     rc;
    guint    n_util = 0;
    guint    n_watts = 0;
    double   util_sum = 0.0;
    double   watts_sum = 0.0;

    if (st->smi_missing) {
        if (st->smi_cooldown > 0) {
            st->smi_cooldown--;
            return FALSE;
        }
        st->smi_missing = FALSE;
    }

    fp = popen(SMI_CMD, "r");
    if (fp == NULL) {
        st->smi_missing = TRUE;
        st->smi_cooldown = SMI_RETRY_TICKS;
        return FALSE;
    }

    /* nvidia-smi prints one CSV line per GPU; aggregate them all. */
    while (fgets(line, sizeof line, fp) != NULL) {
        gchar *save = NULL;
        gchar *util_tok = strtok_r(line, ",", &save);
        gchar *power_tok = strtok_r(NULL, ",", &save);

        if (util_tok != NULL) {
            gchar  *end = NULL;
            gchar  *txt = g_strstrip(util_tok);
            double  v = strtod(txt, &end);

            /* "[N/A]" and other non-numeric output is rejected here. */
            if (end != txt && *end == '\0' && v >= 0.0) {
                util_sum += (v > 100.0) ? 100.0 : v;
                n_util++;
            }
        }

        if (power_tok != NULL) {
            gchar  *end = NULL;
            gchar  *txt = g_strstrip(power_tok);
            double  v = strtod(txt, &end);

            if (end != txt && *end == '\0' && v >= 0.0) {
                watts_sum += v;
                n_watts++;
            }
        }
    }

    rc = pclose(fp);

    got = (n_util > 0) || (n_watts > 0);

    if (!got) {
        st->smi_missing = TRUE;
        st->smi_cooldown = SMI_RETRY_TICKS;
        sdbg(st, "nvidia-smi gave no usable data (exit=%d), retry in %d s",
             rc, SMI_RETRY_TICKS);
        return FALSE;
    }

    out->count = MAX(n_util, n_watts);

    if (n_util > 0) {
        out->have_util = TRUE;
        out->util = util_sum / (double) n_util;
    }

    if (n_watts > 0) {
        out->have_watts = TRUE;
        out->watts = watts_sum;
    }

    out->source = "nvidia-smi";
    return TRUE;
}

/* amdgpu sysfs: gpu_busy_percent plus hwmon/hwmonX/power1_average (microwatts).
 * Every AMD card is scanned and combined (utilisation averaged, power summed). */
static gboolean gpu_via_amdgpu(GpuSample *out)
{
    GDir        *dir;
    const gchar *name;
    guint64      util_sum = 0;
    guint64      watts_uw_sum = 0;
    guint        n_util = 0;
    guint        n_watts = 0;

    dir = g_dir_open("/sys/class/drm", 0, NULL);
    if (dir == NULL)
        return FALSE;

    while ((name = g_dir_read_name(dir)) != NULL) {
        gchar  *devdir;
        gchar  *path;
        guint64 v;

        if (!is_card_name(name))
            continue;

        devdir = g_build_filename("/sys/class/drm", name, "device", NULL);

        /* utilisation — cards without amdgpu (e.g. i915) fail the read here */
        path = g_build_filename(devdir, "gpu_busy_percent", NULL);
        if (read_u64(path, &v)) {
            util_sum += (v > 100) ? 100 : v;
            n_util++;
        }
        g_free(path);

        /* power — first hwmon power1_average under this card */
        {
            gchar   *hwmon_dir = g_build_filename(devdir, "hwmon", NULL);
            GDir    *hd = g_dir_open(hwmon_dir, 0, NULL);
            gboolean got_watts = FALSE;

            if (hd != NULL) {
                const gchar *h;

                while ((h = g_dir_read_name(hd)) != NULL) {
                    if (!g_str_has_prefix(h, "hwmon"))
                        continue;

                    path = g_build_filename(hwmon_dir, h, "power1_average", NULL);
                    if (read_u64(path, &v)) {
                        watts_uw_sum += v;
                        n_watts++;
                        got_watts = TRUE;
                    }
                    g_free(path);

                    if (got_watts)
                        break;
                }
                g_dir_close(hd);
            }
            g_free(hwmon_dir);
        }

        g_free(devdir);
    }

    g_dir_close(dir);

    if (n_util == 0 && n_watts == 0)
        return FALSE;

    out->count = MAX(n_util, n_watts);

    if (n_util > 0) {
        out->have_util = TRUE;
        out->util = (double) util_sum / (double) n_util;
    }

    if (n_watts > 0) {
        out->have_watts = TRUE;
        out->watts = (double) watts_uw_sum / 1e6;   /* uW -> W */
    }

    out->source = "amdgpu sysfs";
    return TRUE;
}

/* Intel i915 / Xe: utilisation approximated by current vs. maximum GT
 * frequency (Intel exposes no gpu_busy_percent). Averaged across cards. */
static gboolean gpu_via_intel(GpuSample *out)
{
    static const gchar *const pairs[][2] = {
        { "device/tile0/gt0/freq0/act_freq", "device/tile0/gt0/freq0/max_freq" },
        { "gt_cur_freq_mhz",                 "gt_RP0_freq_mhz"             },
        { "gt_cur_freq_mhz",                 "gt_max_freq_mhz"             }
    };

    GDir        *dir;
    const gchar *name;
    double       pct_sum = 0.0;
    guint        n_found = 0;

    if (out->have_util)
        return FALSE;

    dir = g_dir_open("/sys/class/drm", 0, NULL);
    if (dir == NULL)
        return FALSE;

    while ((name = g_dir_read_name(dir)) != NULL) {
        gchar    *base;
        guint     p;
        gboolean  got = FALSE;

        if (!is_card_name(name))
            continue;

        base = g_build_filename("/sys/class/drm", name, NULL);

        for (p = 0; p < (guint) G_N_ELEMENTS(pairs) && !got; p++) {
            gchar  *act_path = g_build_filename(base, pairs[p][0], NULL);
            gchar  *max_path = g_build_filename(base, pairs[p][1], NULL);
            guint64 act = 0;
            guint64 freq_max = 0;

            if (read_u64(act_path, &act) && read_u64(max_path, &freq_max) &&
                freq_max > 0) {
                double pct = (double) act * 100.0 / (double) freq_max;

                pct_sum += (pct > 100.0) ? 100.0 : pct;
                n_found++;
                got = TRUE;
            }

            g_free(act_path);
            g_free(max_path);
        }

        g_free(base);
    }

    g_dir_close(dir);

    if (n_found == 0)
        return FALSE;

    out->have_util = TRUE;
    out->util = pct_sum / (double) n_found;
    out->count = n_found;
    out->source = "i915 sysfs";
    return TRUE;
}

static void update_gpu(SysbarStats *st)
{
    GpuSample sample;
    gboolean  found = FALSE;

    memset(&sample, 0, sizeof sample);

#ifdef HAVE_NVML
    found = gpu_via_nvml(st, &sample);
#endif
    if (!found)
        found = gpu_via_nvidia_smi(st, &sample);
    if (!found)
        found = gpu_via_amdgpu(&sample);
    if (!found)
        found = gpu_via_intel(&sample);

    if (!found)
        sdbg(st, "no GPU utilisation source available");

    g_free(st->gpu.source);
    st->gpu.source = (sample.source != NULL) ? g_strdup(sample.source) : NULL;
    st->gpu.available = sample.have_util;
    st->gpu.percent = sample.have_util ? sample.util : 0.0;
    st->gpu.count = sample.count;

    st->gpu_watts_valid = sample.have_watts;
    st->gpu_watts = sample.have_watts ? sample.watts : 0.0;
}

/* ------------------------------------------------------------------------ */
/* Power: CPU package power via RAPL                                        */
/* ------------------------------------------------------------------------ */

/* Pick the best RAPL energy counter once per process:
 *   intel-rapl:0 / amd-rapl:0 (package)  >  any other top-level zone.
 * Sub-zones such as "intel-rapl:0:0" (core/uncore) are ignored: they would
 * double count. Returns silently when unavailable. */
static void rapl_probe(SysbarStats *st)
{
    GDir        *dir;
    const gchar *name;
    gchar       *best_path = NULL;
    gchar       *best_zone = NULL;
    gint         best_score = -1;

    if (st->rapl_probed)
        return;

    st->rapl_probed = TRUE;

    dir = g_dir_open("/sys/class/powercap", 0, NULL);
    if (dir == NULL) {
        sdbg(st, "no /sys/class/powercap (RAPL unavailable)");
        return;
    }

    while ((name = g_dir_read_name(dir)) != NULL) {
        const gchar *colon;
        gchar       *path;
        gint         score;

        if (!g_str_has_prefix(name, "intel-rapl") &&
            !g_str_has_prefix(name, "amd-rapl"))
            continue;

        colon = strchr(name, ':');
        if (colon == NULL)
            continue;                        /* container directory */
        if (strchr(colon + 1, ':') != NULL)
            continue;                        /* sub-zone (0:0)      */

        path = g_build_filename("/sys/class/powercap", name, "energy_uj", NULL);
        if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
            g_free(path);
            continue;
        }

        if (g_strcmp0(name, "intel-rapl:0") == 0 ||
            g_strcmp0(name, "amd-rapl:0") == 0)
            score = 3;
        else
            score = 2;

        if (score > best_score) {
            g_free(best_path);
            g_free(best_zone);
            best_path = path;
            best_zone = g_strdup(name);
            best_score = score;
        } else {
            g_free(path);
        }
    }

    g_dir_close(dir);

    if (best_path == NULL) {
        sdbg(st, "no top-level RAPL zone found");
        return;
    }

    st->rapl_path = best_path;
    st->rapl_zone = best_zone;

    {
        gchar  *max_path = g_build_filename("/sys/class/powercap", best_zone,
                                            "max_energy_range_uj", NULL);
        guint64 max_uj = 0;

        if (read_u64(max_path, &max_uj)) {
            st->rapl_max_uj = max_uj;
            st->rapl_have_max = TRUE;
        }
        g_free(max_path);
    }

    sdbg(st, "using RAPL zone %s", st->rapl_zone);
}

/* Package wattage from the energy_uj delta. FALSE on the first sample and
 * whenever the counter cannot be read (typically mode 0400, root-only). */
static gboolean rapl_sample(SysbarStats *st, double *watts_out)
{
    guint64 now_uj = 0;
    gint64  now_us;
    gint64  dt_us;
    guint64 delta;
    double  watts;

    rapl_probe(st);

    if (st->rapl_path == NULL)
        return FALSE;

    if (!read_u64(st->rapl_path, &now_uj)) {
        if (!st->rapl_warned) {
            st->rapl_warned = TRUE;
            sdbg(st, "%s is not readable by this user (mode 0400 is the norm) "
                    "-> PWR falls back", st->rapl_path);
        }
        st->rapl_have_prev = FALSE;
        return FALSE;
    }

    now_us = g_get_monotonic_time();

    if (!st->rapl_have_prev) {
        st->rapl_prev_uj = now_uj;
        st->rapl_prev_us = now_us;
        st->rapl_have_prev = TRUE;
        return FALSE;
    }

    dt_us = now_us - st->rapl_prev_us;
    if (dt_us <= 0)
        return FALSE;

    if (now_uj >= st->rapl_prev_uj) {
        delta = now_uj - st->rapl_prev_uj;
    } else if (st->rapl_have_max) {
        /* counter wrapped at max_energy_range_uj */
        delta = (st->rapl_max_uj - st->rapl_prev_uj) + now_uj;
    } else {
        sdbg(st, "RAPL counter went backwards without a known range, skipping");
        delta = 0;
    }

    st->rapl_prev_uj = now_uj;
    st->rapl_prev_us = now_us;

    watts = ((double) delta / ((double) dt_us / 1e6)) / 1e6;   /* uJ/s -> W */

    if (!(watts >= 0.0) || watts > 2000.0)
        return FALSE;

    *watts_out = watts;
    return TRUE;
}

/* ------------------------------------------------------------------------ */
/* Power: battery                                                           */
/* ------------------------------------------------------------------------ */

/* Fill the battery fields from the first /sys/class/power_supply/BAT*.
 * power_now (uW) is preferred; current_now * voltage_now (uA * uV = pW)
 * is the fallback. Returns TRUE if a battery was found. */
static gboolean battery_sample(SysbarStats *st, SysbarPower *pwr)
{
    GDir        *dir;
    const gchar *name;
    gboolean     found = FALSE;

    dir = g_dir_open("/sys/class/power_supply", 0, NULL);
    if (dir == NULL)
        return FALSE;

    while ((name = g_dir_read_name(dir)) != NULL) {
        gchar  *base;
        gchar   status[64];
        guint64 value = 0;
        guint64 current = 0;
        guint64 voltage = 0;

        if (!g_str_has_prefix(name, "BAT"))
            continue;

        base = g_build_filename("/sys/class/power_supply", name, NULL);

        /* capacity (%) */
        {
            gchar *p = g_build_filename(base, "capacity", NULL);

            if (read_u64(p, &value) && value <= 100) {
                pwr->have_battery = TRUE;
                pwr->battery_percent = (gint) value;
            }
            g_free(p);
        }

        /* status (Charging / Discharging / Full / Unknown) */
        {
            gchar *p = g_build_filename(base, "status", NULL);

            if (read_text(p, status, sizeof status)) {
                g_free(pwr->battery_status);
                pwr->battery_status = g_strdup(status);
            }
            g_free(p);
        }

        /* power_now (uW) */
        {
            gchar *p = g_build_filename(base, "power_now", NULL);

            if (read_u64(p, &value) && value > 0) {
                pwr->have_battery_watts = TRUE;
                pwr->battery_watts = (double) value / 1e6;
            }
            g_free(p);
        }

        /* current_now * voltage_now (uA * uV = pW) */
        if (!pwr->have_battery_watts) {
            gchar *pc = g_build_filename(base, "current_now", NULL);
            gchar *pv = g_build_filename(base, "voltage_now", NULL);

            if (read_u64(pc, &current) && read_u64(pv, &voltage) &&
                current > 0 && voltage > 0) {
                pwr->have_battery_watts = TRUE;
                pwr->battery_watts = (double) current * (double) voltage / 1e12;
            }
            g_free(pc);
            g_free(pv);
        }

        g_free(base);
        found = TRUE;
        break;   /* the first battery is enough */
    }

    g_dir_close(dir);

    if (found)
        sdbg(st, "battery: %d%% %s, %.1f W", pwr->battery_percent,
             pwr->battery_status != NULL ? pwr->battery_status : "?",
             pwr->have_battery_watts ? pwr->battery_watts : 0.0);

    return found;
}

/* ------------------------------------------------------------------------ */
/* Power: combined decision + human readable breakdown                      */
/* ------------------------------------------------------------------------ */

static void update_power(SysbarStats *st)
{
    SysbarPower *pwr = &st->power;
    GString     *detail;
    gchar        buf[32];
    double       cpu_watts = 0.0;
    gboolean     have_cpu;
    gboolean     have_gpu = st->gpu_watts_valid;
    double       gpu_watts = st->gpu_watts;

    /* The battery is always refreshed: it is also part of the tooltip. */
    g_clear_pointer(&pwr->battery_status, g_free);
    pwr->have_battery = FALSE;
    pwr->have_battery_watts = FALSE;
    pwr->battery_percent = -1;
    pwr->battery_watts = 0.0;
    (void) battery_sample(st, pwr);

    have_cpu = rapl_sample(st, &cpu_watts);

    pwr->have_cpu = have_cpu;
    pwr->cpu_watts = have_cpu ? cpu_watts : 0.0;
    g_free(pwr->cpu_source);
    pwr->cpu_source = (have_cpu && st->rapl_zone != NULL)
                          ? g_strdup(st->rapl_zone) : NULL;

    pwr->have_gpu = have_gpu;
    pwr->gpu_watts = have_gpu ? gpu_watts : 0.0;
    g_free(pwr->gpu_source);
    pwr->gpu_source = (have_gpu && st->gpu.source != NULL)
                          ? g_strdup(st->gpu.source) : NULL;

    detail = g_string_new(NULL);

    if (have_cpu && have_gpu) {
        pwr->source = SYSBAR_PWR_CPU_GPU;
        pwr->watts = cpu_watts + gpu_watts;
        g_string_append_printf(detail,
            "CPU %.1f W (%s) + GPU %.1f W (%s) = ~%.1f W estimate "
            "(excludes fans, disks and PSU losses -- not wall power)",
            cpu_watts, pwr->cpu_source != NULL ? pwr->cpu_source : "RAPL",
            gpu_watts, pwr->gpu_source != NULL ? pwr->gpu_source : "GPU",
            pwr->watts);
    } else if (have_cpu) {
        pwr->source = SYSBAR_PWR_CPU;
        pwr->watts = cpu_watts;
        g_string_append_printf(detail,
            "CPU package %.1f W (%s); GPU power unreadable (not wall power)",
            cpu_watts, pwr->cpu_source != NULL ? pwr->cpu_source : "RAPL");
    } else if (have_gpu) {
        pwr->source = SYSBAR_PWR_GPU;
        pwr->watts = gpu_watts;
        g_string_append_printf(detail,
            "GPU %.1f W (%s) only; CPU power unreadable "
            "(RAPL is root-only on most kernels)", gpu_watts,
            pwr->gpu_source != NULL ? pwr->gpu_source : "GPU");
    } else if (pwr->have_battery_watts) {
        pwr->source = SYSBAR_PWR_BATTERY;
        pwr->watts = pwr->battery_watts;
        g_string_append_printf(detail, "Battery %d%% %s: %.1f W %s",
            pwr->battery_percent,
            pwr->battery_status != NULL ? pwr->battery_status : "",
            pwr->battery_watts,
            (pwr->battery_status != NULL &&
             g_ascii_strcasecmp(pwr->battery_status, "Charging") == 0)
                ? "into the battery" : "drawn from the battery");
    } else {
        pwr->source = SYSBAR_PWR_UNKNOWN;
        pwr->watts = 0.0;
        g_string_append(detail,
            "no power telemetry: RAPL unreadable (root-only), "
            "no GPU power, no battery");
    }

    if (pwr->have_battery && !pwr->have_battery_watts) {
        g_string_append_printf(detail, "; battery %d%% %s",
            pwr->battery_percent,
            pwr->battery_status != NULL ? pwr->battery_status : "");
    }

    sysbar_fmt_watts(pwr->watts, TRUE, buf, sizeof buf);
    sdbg(st, "power %s: %s", buf, detail->str);

    g_free(pwr->detail);
    pwr->detail = g_string_free(detail, FALSE);
}

/* ------------------------------------------------------------------------ */
/* Storage                                                                  */
/* ------------------------------------------------------------------------ */

static void free_disk(gpointer data)
{
    SysbarDisk *disk = data;

    if (disk == NULL)
        return;

    g_free(disk->mount);
    g_free(disk);
}

/* statvfs() one mount point and append the result to st->disks. */
static void storage_add_mount(SysbarStats *st, const gchar *mount)
{
    SysbarDisk      *disk;
    struct statvfs   vfs;
    guint64          frsize;

    disk = g_new0(SysbarDisk, 1);
    disk->mount = g_strdup(mount);

    if (statvfs(mount, &vfs) == 0 && vfs.f_blocks > 0) {
        /* f_frsize is the fragment size; f_bsize is the fallback. */
        frsize = (vfs.f_frsize != 0) ? (guint64) vfs.f_frsize
                                     : (guint64) vfs.f_bsize;

        disk->total_bytes = (guint64) vfs.f_blocks * frsize;
        disk->free_bytes  = (guint64) vfs.f_bfree * frsize;
        disk->avail_bytes = (guint64) vfs.f_bavail * frsize;
        disk->used_bytes  = (disk->total_bytes > disk->free_bytes)
                                ? disk->total_bytes - disk->free_bytes : 0;

        if (disk->total_bytes > 0) {
            disk->percent_used  = (double) disk->used_bytes * 100.0 /
                                  (double) disk->total_bytes;
            disk->percent_avail = (double) disk->avail_bytes * 100.0 /
                                  (double) disk->total_bytes;
        }
        disk->available = TRUE;
    } else {
        sdbg(st, "statvfs('%s') failed, showing DSK N/A", mount);
        disk->available = FALSE;
    }

    g_ptr_array_add(st->disks, disk);
}

/* TRUE when a /proc/mounts entry is a real, local block device. Virtual
 * filesystems (proc, sysfs, tmpfs, overlay, ...) and network filesystems
 * (nfs, cifs, ...) never carry a "/dev/" source here; snap's loop-mounted
 * squashfs uses /dev/loop and is skipped explicitly. */
static gboolean mount_is_storage_device(const gchar *device, const gchar *fstype)
{
    static const gchar *const non_storage_fs[] = {
        "squashfs", "iso9660", "udf", "swap"
    };
    guint i;

    if (device == NULL || fstype == NULL)
        return FALSE;

    if (!g_str_has_prefix(device, "/dev/"))
        return FALSE;

    /* Loop mounts (snap images, ISO files) are not physical drives. */
    if (g_str_has_prefix(device, "/dev/loop"))
        return FALSE;

    for (i = 0; i < G_N_ELEMENTS(non_storage_fs); i++) {
        if (g_ascii_strcasecmp(fstype, non_storage_fs[i]) == 0)
            return FALSE;
    }

    return TRUE;
}

/* Auto-discover every mounted physical device from /proc/mounts, one entry per
 * device (bind mounts and btrfs subvolumes share a device and are deduped). */
static void storage_auto(SysbarStats *st)
{
    gchar      *contents;
    gchar     **lines;
    GHashTable *seen;
    gint        i;

    contents = slurp_file("/proc/mounts");
    if (contents == NULL) {
        sdbg(st, "cannot read /proc/mounts (storage N/A)");
        return;
    }

    seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    lines = g_strsplit(contents, "\n", -1);

    for (i = 0; lines[i] != NULL; i++) {
        gchar  *line = g_strstrip(lines[i]);
        gchar **fields;

        if (*line == '\0')
            continue;

        /* /proc/mounts fields are separated by a single space and never
         * contain one (mount points with spaces arrive as \040 escapes):
         *   device mountpoint fstype options freq passno */
        fields = g_strsplit(line, " ", -1);
        if (fields[0] != NULL && fields[1] != NULL && fields[2] != NULL &&
            mount_is_storage_device(fields[0], fields[2]) &&
            !g_hash_table_contains(seen, fields[0])) {
            g_hash_table_add(seen, g_strdup(fields[0]));
            storage_add_mount(st, fields[1]);
        }
        g_strfreev(fields);
    }

    g_strfreev(lines);
    g_free(contents);
    g_hash_table_destroy(seen);

    sdbg(st, "storage auto: %u physical block device(s)", st->disks->len);
}

static void update_storage(SysbarStats *st)
{
    gchar **paths;
    gint    i;

    /* Frees the previous SysbarDisk* elements (free func set in _new). */
    g_ptr_array_set_size(st->disks, 0);

    if (st->mounts == NULL)
        return;

    /* "auto" (the default) discovers every mounted block device instead of a
     * hard-coded list, so extra drives are picked up without configuration. */
    if (g_ascii_strcasecmp(st->mounts, "auto") == 0) {
        storage_auto(st);
        return;
    }

    paths = g_strsplit(st->mounts, ",", -1);

    for (i = 0; paths[i] != NULL; i++) {
        gchar *mount = g_strstrip(paths[i]);

        if (*mount == '\0')
            continue;

        storage_add_mount(st, mount);
    }

    g_strfreev(paths);
}

/* ------------------------------------------------------------------------ */
/* Lifecycle                                                                */
/* ------------------------------------------------------------------------ */

SysbarStats *sysbar_stats_new(const gchar *iface_hint, const gchar *mounts,
                              gboolean debug)
{
    SysbarStats *st = g_new0(SysbarStats, 1);

    if (iface_hint != NULL && *iface_hint != '\0')
        st->iface_hint = g_strdup(iface_hint);
    else if (g_strcmp0(NET_IFACE, "") != 0)
        st->iface_hint = g_strdup(NET_IFACE);

    if (mounts != NULL && *mounts != '\0')
        st->mounts = g_strdup(mounts);
    else
        st->mounts = g_strdup(STORAGE_MOUNTS);

    st->debug = debug;
    st->disks = g_ptr_array_new_with_free_func(free_disk);
    st->power.battery_percent = -1;

    sdbg(st, "collector ready (iface=%s mounts=%s tick=%ds)",
         st->iface_hint != NULL ? st->iface_hint : "auto",
         st->mounts, TICK_SECONDS);

    return st;
}

void sysbar_stats_update(SysbarStats *st)
{
    g_return_if_fail(st != NULL);

    update_net(st);
    update_mem(st);
    update_cpu(st);
    update_gpu(st);     /* also fills gpu_watts, consumed by update_power() */
    update_power(st);
    update_storage(st);
}

void sysbar_stats_free(SysbarStats *st)
{
    if (st == NULL)
        return;

    g_free(st->iface_hint);
    g_free(st->mounts);

    g_free(st->net.iface);
    g_free(st->cpu.temp_source);
    g_free(st->gpu.source);

    g_free(st->power.cpu_source);
    g_free(st->power.gpu_source);
    g_free(st->power.battery_status);
    g_free(st->power.detail);

    g_free(st->rapl_path);
    g_free(st->rapl_zone);

    g_ptr_array_free(st->disks, TRUE);

    g_free(st);
}
