/*
 * main.c -- sysbar-indicator
 *
 * A tiny always-on system monitor for the GNOME top bar, written in C11 with
 * GTK3 + Ayatana AppIndicator3 (StatusNotifierItem, works on Wayland and X11).
 * There is no window: the process only owns a tray indicator with a text label,
 * a small menu and a 1 Hz timer.
 *
 *     ↓ 1.2M ↑ 0.3M  |  RAM 6.2/16G 39%  |  CPU 23% 48°C  |  GPU 23%  |  PWR ~180W  |  DSK 120/465G 26%
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <gtk/gtk.h>

/* Support both the Ayatana fork (Ubuntu >= 22.04) and classic libappindicator. */
#if defined(__has_include)
#  if __has_include(<libayatana-appindicator/app-indicator.h>)
#    include <libayatana-appindicator/app-indicator.h>
#  elif __has_include(<libappindicator/app-indicator.h>)
#    include <libappindicator/app-indicator.h>
#  endif
#else
#  include <libayatana-appindicator/app-indicator.h>
#endif

#include <glib-unix.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stats.h"

#ifndef SYSBAR_VERSION
#define SYSBAR_VERSION "1.0.0"
#endif

/* app_indicator_set_tooltip() exists since libayatana-appindicator 0.6.0.
 * The StatusNotifierItem ToolTip is honoured by KDE/Plasma; GNOME's
 * appindicator extension shows the *title* as tooltip instead, so both are
 * set below. */
#ifdef AYATANA_APP_INDICATOR_CHECK_VERSION
#  if AYATANA_APP_INDICATOR_CHECK_VERSION(0, 6, 0)
#    define SYSBAR_HAVE_INDICATOR_TOOLTIP 1
#  endif
#endif

#define SYSBAR_APP_ID "sysbar-indicator"
#define SYSBAR_ICON_DESC "Sysbar system monitor"

/* Segment separator used inside the compact label. Two spaces on each side of
 * the bar give the fields room to breathe without wasting top-bar width.
 * Keep SYSBAR_LABEL_GUIDE in sync with it, otherwise the reserved width (and
 * therefore the layout stability) no longer matches the real label. */
#define SYSBAR_LABEL_SEP "  |  "

/* Guide string: same structure as the real label, but with "worst case"
 * widths, so the top bar does not jump around while numbers change. */
#define SYSBAR_LABEL_GUIDE \
    "↓ 9999M ↑ 9999M" SYSBAR_LABEL_SEP "RAM 99/99G 99%" SYSBAR_LABEL_SEP \
    "CPU 99% 99°C" SYSBAR_LABEL_SEP "GPU 99%" SYSBAR_LABEL_SEP "PWR ~999W" \
    SYSBAR_LABEL_SEP "DSK 9999/9999G 99%"

typedef struct {
    AppIndicator *indicator;
    GtkWidget    *menu;
    GtkWidget    *details_item;
    SysbarStats  *stats;
    guint         tick_source;
    guint         sigint_source;
    guint         sigterm_source;
    gboolean      debug;
} SysbarApp;

/* ------------------------------------------------------------------------ */
/* Helpers                                                                  */
/* ------------------------------------------------------------------------ */

static void dbg(gboolean enabled, const char *fmt, ...)
{
    va_list ap;

    if (!enabled)
        return;

    fputs("[sysbar] ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* First icon name that exists in the current icon theme. */
static const gchar *pick_icon(void)
{
    static const gchar *const candidates[] = {
        "io.github.devm75.SysbarIndicator", /* installed app icon (if installed) */
        "network-transmit-receive",         /* preferred stock symbol          */
        "applications-system",              /* fallback: gear                  */
        "dialog-information"                /* last resort                     */
    };
    GtkIconTheme *theme = gtk_icon_theme_get_default();
    guint         i;

    if (theme != NULL) {
        for (i = 0; i < G_N_ELEMENTS(candidates); i++) {
            if (gtk_icon_theme_has_icon(theme, candidates[i]))
                return candidates[i];
        }
    }

    return "dialog-information";
}

/* ------------------------------------------------------------------------ */
/* Text rendering                                                           */
/* ------------------------------------------------------------------------ */

/* Compact one-line label for the top bar. */
static gchar *build_label(const SysbarStats *st)
{
    GString *s = g_string_new(NULL);
    gchar    b1[16];
    gchar    b2[16];
    gchar    pw[16];

    /* 1) throughput */
    if (st->net.have_rate) {
        sysbar_fmt_rate(st->net.rx_bps, TRUE, b1, sizeof b1);
        sysbar_fmt_rate(st->net.tx_bps, TRUE, b2, sizeof b2);
        g_string_append_printf(s, "↓ %s ↑ %s", b1, b2);
    } else {
        g_string_append(s, "↓ -- ↑ --");
    }

    /* 2) RAM */
    if (st->mem.available) {
        sysbar_fmt_gb(st->mem.used_kb * 1024ULL, b1, sizeof b1);
        sysbar_fmt_gb(st->mem.total_kb * 1024ULL, b2, sizeof b2);
        g_string_append_printf(s, SYSBAR_LABEL_SEP "RAM %s/%sG %.0f%%",
                               b1, b2, st->mem.percent);
    } else {
        g_string_append(s, SYSBAR_LABEL_SEP "RAM N/A");
    }

    /* 3) CPU: utilisation, plus the temperature when a sensor answers */
    if (st->cpu.available) {
        if (st->cpu.have_temp)
            g_string_append_printf(s, SYSBAR_LABEL_SEP "CPU %.0f%% %.0f°C",
                                   st->cpu.percent, st->cpu.temp_c);
        else
            g_string_append_printf(s, SYSBAR_LABEL_SEP "CPU %.0f%%", st->cpu.percent);
    } else {
        g_string_append(s, SYSBAR_LABEL_SEP "CPU N/A");
    }

    /* 4) GPU */
    if (st->gpu.available)
        g_string_append_printf(s, SYSBAR_LABEL_SEP "GPU %.0f%%", st->gpu.percent);
    else
        g_string_append(s, SYSBAR_LABEL_SEP "GPU N/A");

    /* 5) power */
    switch (st->power.source) {
    case SYSBAR_PWR_CPU:
    case SYSBAR_PWR_GPU:
    case SYSBAR_PWR_CPU_GPU:
        sysbar_fmt_watts(st->power.watts, TRUE, pw, sizeof pw);
        g_string_append_printf(s, SYSBAR_LABEL_SEP "PWR %s", pw);
        break;
    case SYSBAR_PWR_BATTERY:
        sysbar_fmt_watts(st->power.watts, FALSE, pw, sizeof pw);
        g_string_append_printf(s, SYSBAR_LABEL_SEP "BAT %d%% %s",
                               st->power.battery_percent >= 0 ? st->power.battery_percent : 0,
                               pw);
        break;
    case SYSBAR_PWR_UNKNOWN:
    default:
        g_string_append(s, SYSBAR_LABEL_SEP "PWR N/A");
        break;
    }

    /* 6) storage: sum of every readable mount (all detected drives) */
    {
        guint64 total = 0;
        guint64 used  = 0;
        guint   i;

        for (i = 0; i < st->disks->len; i++) {
            const SysbarDisk *disk = g_ptr_array_index(st->disks, i);

            if (!disk->available)
                continue;
            total += disk->total_bytes;
            used  += disk->used_bytes;
        }

        if (total > 0) {
            gboolean tib = ((double) total / SYSBAR_GIB) >= 1000.0;

            sysbar_fmt_size(used, tib, b1, sizeof b1);
            sysbar_fmt_size(total, tib, b2, sizeof b2);
            g_string_append_printf(s, SYSBAR_LABEL_SEP "DSK %s/%s %.0f%%",
                                   b1, b2, (double) used * 100.0 / (double) total);
        } else {
            g_string_append(s, SYSBAR_LABEL_SEP "DSK N/A");
        }
    }

    return g_string_free(s, FALSE);
}

/* Multi-line, full precision details (indicator title, tooltip and menu). */
static gchar *build_details(const SysbarStats *st)
{
    GString *s = g_string_new(NULL);
    gchar    b1[32];
    gchar    b2[32];
    guint    i;

    g_string_append_printf(s, "Sysbar system monitor %s\n", SYSBAR_VERSION);

    /* network */
    if (st->net.iface != NULL) {
        if (st->net.have_rate) {
            sysbar_fmt_rate(st->net.rx_bps, FALSE, b1, sizeof b1);
            sysbar_fmt_rate(st->net.tx_bps, FALSE, b2, sizeof b2);
            g_string_append_printf(s, "Network (%s%s): down %s, up %s\n",
                                   st->net.iface,
                                   st->net.aggregated ? ", aggregated" : "",
                                   b1, b2);
        } else {
            g_string_append_printf(s, "Network (%s): measuring...\n", st->net.iface);
        }
    } else {
        g_string_append(s, "Network: N/A (/proc/net/dev unreadable)\n");
    }

    /* memory */
    if (st->mem.available) {
        g_string_append_printf(s,
                               "Memory: %.2f / %.2f GiB used (%.1f%%), %.2f GiB available\n",
                               (double) st->mem.used_kb / 1048576.0,
                               (double) st->mem.total_kb / 1048576.0,
                               st->mem.percent,
                               (double) st->mem.avail_kb / 1048576.0);
    } else {
        g_string_append(s, "Memory: N/A (/proc/meminfo unreadable)\n");
    }

    /* cpu */
    if (st->cpu.available) {
        g_string_append_printf(s, "CPU: %.1f%% busy (%u core%s)", st->cpu.percent,
                               st->cpu.cores, st->cpu.cores == 1 ? "" : "s");
        if (st->cpu.have_temp)
            g_string_append_printf(s, ", %.1f °C (%s)", st->cpu.temp_c,
                                   st->cpu.temp_source != NULL
                                       ? st->cpu.temp_source : "sensor");
        g_string_append(s, "\n");
    } else if (st->cpu.have_temp) {
        g_string_append_printf(s, "CPU: %.1f °C (%s), load measuring...\n",
                               st->cpu.temp_c,
                               st->cpu.temp_source != NULL
                                   ? st->cpu.temp_source : "sensor");
    } else {
        g_string_append(s, "CPU: N/A (/proc/stat unreadable, no temperature sensor)\n");
    }

    /* gpu */
    if (st->gpu.available) {
        if (st->gpu.count > 1)
            g_string_append_printf(s, "GPU: %.1f%% busy across %u GPUs (source: %s)\n",
                                   st->gpu.percent, st->gpu.count,
                                   st->gpu.source != NULL ? st->gpu.source : "unknown");
        else
            g_string_append_printf(s, "GPU: %.1f%% busy (source: %s)\n", st->gpu.percent,
                                   st->gpu.source != NULL ? st->gpu.source : "unknown");
    } else {
        g_string_append(s, "GPU: N/A (no NVML, nvidia-smi, amdgpu or i915 source)\n");
    }

    /* power */
    g_string_append_printf(s, "Power: %s\n",
                           st->power.detail != NULL ? st->power.detail : "N/A");

    /* storage */
    if (st->disks->len == 0)
        g_string_append(s, "Disk: N/A (no storage found)\n");

    for (i = 0; i < st->disks->len; i++) {
        const SysbarDisk *disk = g_ptr_array_index(st->disks, i);

        if (!disk->available) {
            g_string_append_printf(s, "Disk %s: N/A (statvfs failed / not mounted)\n",
                                   disk->mount);
            continue;
        }

        g_string_append_printf(s,
                               "Disk %s: %.1f / %.1f GiB used (%.1f%%), "
                               "%.1f GiB available to users (%.1f%%)\n",
                               disk->mount,
                               (double) disk->used_bytes / SYSBAR_GIB,
                               (double) disk->total_bytes / SYSBAR_GIB,
                               disk->percent_used,
                               (double) disk->avail_bytes / SYSBAR_GIB,
                               disk->percent_avail);
    }

    return g_string_free(s, FALSE);
}

/* ------------------------------------------------------------------------ */
/* Indicator plumbing                                                       */
/* ------------------------------------------------------------------------ */

static void refresh(SysbarApp *app)
{
    gchar *label;
    gchar *details;

    sysbar_stats_update(app->stats);

    label = build_label(app->stats);
    details = build_details(app->stats);

    /* Compact label next to the icon. `guide` reserves the maximum width so
     * the bar does not shift when the numbers grow. */
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    app_indicator_set_label(app->indicator, label, SYSBAR_LABEL_GUIDE);
    G_GNUC_END_IGNORE_DEPRECATIONS

    /* GNOME's appindicator extension renders the title as the tooltip. */
    app_indicator_set_title(app->indicator, details);

#ifdef SYSBAR_HAVE_INDICATOR_TOOLTIP
    /* Native StatusNotifierItem tooltip (KDE, waybar, ...). Harmless on GNOME. */
    app_indicator_set_tooltip(app->indicator, NULL, SYSBAR_ICON_DESC, details);
#endif

    if (app->details_item != NULL)
        gtk_menu_item_set_label(GTK_MENU_ITEM(app->details_item), details);

    dbg(app->debug, "label: %s", label);

    g_free(label);
    g_free(details);
}

static void request_quit(SysbarApp *app)
{
    if (app->tick_source != 0) {
        g_source_remove(app->tick_source);
        app->tick_source = 0;
    }

    gtk_main_quit();
}

static gboolean on_tick(gpointer data)
{
    refresh((SysbarApp *) data);
    return G_SOURCE_CONTINUE;
}

static void on_quit_activate(GtkMenuItem *item G_GNUC_UNUSED, gpointer data)
{
    request_quit((SysbarApp *) data);
}

static gboolean on_unix_signal(gpointer data)
{
    request_quit((SysbarApp *) data);
    return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------------ */
/* Command line                                                             */
/* ------------------------------------------------------------------------ */

static void usage(const gchar *prog)
{
    g_print("Usage: %s [OPTIONS]\n"
            "\n"
            "Live network / RAM / CPU / GPU / power / disk metrics in the GNOME top bar.\n"
            "\n"
            "Options:\n"
            "  --iface NAME|all   network interface to sample (default: auto)\n"
            "  --mounts LIST      storage mounts, or \"auto\" to detect all drives (default: \"%s\")\n"
            "  --once             print a single snapshot and exit (no GUI)\n"
            "  --debug            verbose diagnostics on stderr\n"
            "  --version, -V      print version and exit\n"
            "  --help, -h         this help\n"
            "\n"
            "Environment: SYSBAR_IFACE, SYSBAR_MOUNTS, SYSBAR_DEBUG=1\n",
            prog, STORAGE_MOUNTS);
}

/* Head-less mode: two samples one tick apart so the rate delta exists. */
static gint run_once(const gchar *iface, const gchar *mounts, gboolean debug)
{
    SysbarStats *st = sysbar_stats_new(iface, mounts, debug);
    gchar       *label;
    gchar       *details;

    sysbar_stats_update(st);
    g_usleep((gulong) TICK_SECONDS * G_USEC_PER_SEC);
    sysbar_stats_update(st);

    label = build_label(st);
    details = build_details(st);

    g_print("%s\n%s", label, details);

    g_free(label);
    g_free(details);
    sysbar_stats_free(st);

    return 0;
}

/* ------------------------------------------------------------------------ */
/* main                                                                     */
/* ------------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    SysbarApp    app;
    const gchar *iface = NULL;
    const gchar *mounts = NULL;
    const gchar *env;
    gboolean     debug = FALSE;
    gboolean     once = FALSE;
    GtkWidget   *quit_item;
    GtkWidget   *separator;
    gint         i;

    memset(&app, 0, sizeof app);

    /* Environment defaults first, command line wins. */
    if ((env = g_getenv("SYSBAR_IFACE")) != NULL)
        iface = env;
    if ((env = g_getenv("SYSBAR_MOUNTS")) != NULL)
        mounts = env;
    if ((env = g_getenv("SYSBAR_DEBUG")) != NULL && *env != '\0' && g_strcmp0(env, "0") != 0)
        debug = TRUE;

    for (i = 1; i < argc; i++) {
        if (g_strcmp0(argv[i], "--once") == 0) {
            once = TRUE;
        } else if (g_strcmp0(argv[i], "--debug") == 0) {
            debug = TRUE;
        } else if (g_strcmp0(argv[i], "--iface") == 0 && i + 1 < argc) {
            iface = argv[++i];
        } else if (g_strcmp0(argv[i], "--mounts") == 0 && i + 1 < argc) {
            mounts = argv[++i];
        } else if (g_strcmp0(argv[i], "--help") == 0 || g_strcmp0(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 0;
        } else if (g_strcmp0(argv[i], "--version") == 0 || g_strcmp0(argv[i], "-V") == 0) {
            g_print("sysbar-indicator %s\n", SYSBAR_VERSION);
            return 0;
        } else {
            g_printerr("Unknown argument: %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }

    if (once)
        return run_once(iface, mounts, debug);

    /* GTK is needed for the GtkMenu; no window is ever created. This works on
     * both Wayland and X11 sessions. */
    gtk_init(&argc, &argv);

    app.debug = debug;
    app.stats = sysbar_stats_new(iface, mounts, debug);

    /* app_indicator_new() is marked deprecated in libayatana-appindicator
     * 0.5.x although there is no replacement for plain (themed) icons, so the
     * deprecation warning is silenced locally instead of failing -Werror. */
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    app.indicator = app_indicator_new(SYSBAR_APP_ID, pick_icon(),
                                     APP_INDICATOR_CATEGORY_SYSTEM_SERVICES);
    G_GNUC_END_IGNORE_DEPRECATIONS

    if (app.indicator == NULL) {
        g_printerr("sysbar-indicator: cannot create the AppIndicator "
                   "(is gnome-shell-extension-appindicator enabled?)\n");
        sysbar_stats_free(app.stats);
        return 1;
    }

    app_indicator_set_icon_full(app.indicator, pick_icon(), SYSBAR_ICON_DESC);
    app_indicator_set_title(app.indicator, SYSBAR_ICON_DESC);
    app_indicator_set_status(app.indicator, APP_INDICATOR_STATUS_ACTIVE);

    /* Small menu: read-only details + Quit. */
    app.menu = gtk_menu_new();

    app.details_item = gtk_menu_item_new_with_label("Sysbar system monitor");
    gtk_widget_set_sensitive(app.details_item, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(app.menu), app.details_item);

    separator = gtk_separator_menu_item_new();
    gtk_menu_shell_append(GTK_MENU_SHELL(app.menu), separator);

    quit_item = gtk_menu_item_new_with_label("Quit");
    g_signal_connect(quit_item, "activate", G_CALLBACK(on_quit_activate), &app);
    gtk_menu_shell_append(GTK_MENU_SHELL(app.menu), quit_item);

    gtk_widget_show_all(app.menu);
    app_indicator_set_menu(app.indicator, GTK_MENU(app.menu));

    /* Clean shutdown on Ctrl-C / systemd stop. */
    app.sigint_source = g_unix_signal_add(SIGINT, on_unix_signal, &app);
    app.sigterm_source = g_unix_signal_add(SIGTERM, on_unix_signal, &app);

    /* First paint, then one update per second. */
    refresh(&app);
    app.tick_source = g_timeout_add_seconds(TICK_SECONDS, on_tick, &app);

    gtk_main();

    /* Cleanup (reached via Quit, SIGINT or SIGTERM). */
    if (app.tick_source != 0) {
        g_source_remove(app.tick_source);
        app.tick_source = 0;
    }
    if (app.sigint_source != 0)
        g_source_remove(app.sigint_source);
    if (app.sigterm_source != 0)
        g_source_remove(app.sigterm_source);

    if (app.menu != NULL) {
        gtk_widget_destroy(app.menu);
        app.menu = NULL;
        app.details_item = NULL;
    }

    if (app.indicator != NULL) {
        g_object_unref(app.indicator);
        app.indicator = NULL;
    }

    sysbar_stats_free(app.stats);
    app.stats = NULL;

    return 0;
}
