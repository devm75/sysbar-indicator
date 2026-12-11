/*
 * stats.h -- data collection layer for sysbar-indicator.
 *
 * Everything in here is plain C11 + GLib (no GTK, no AppIndicator), so the
 * whole data layer can be compiled, unit-tested or run head-less
 * (`sysbar-indicator --once`) without a display server.
 *
 * All collectors are read-only and need no privileges. Every collector
 * degrades gracefully: a missing / unreadable / permission-denied source
 * simply leaves the corresponding "available"/"have_*" flag at FALSE and the
 * UI prints "N/A".
 */

#ifndef SYSBAR_STATS_H
#define SYSBAR_STATS_H

#include <glib.h>

/* ------------------------------------------------------------------------ */
/* Tunables -- can be overridden at build time with -DNAME=...              */
/* ------------------------------------------------------------------------ */

/* Interface used for throughput. "" (the default) means auto-detect:
 * default route -> first non-loopback -> sum of all non-loopback.
 * The literal value "all" forces the sum of every non-loopback interface. */
#ifndef NET_IFACE
#define NET_IFACE ""
#endif

/* Which filesystems are reported. "auto" (the default) discovers every mounted
 * local block device from /proc/mounts, so additional drives are picked up
 * without configuration; any other value is a comma-separated list of mount
 * points to statvfs(). */
#ifndef STORAGE_MOUNTS
#define STORAGE_MOUNTS "auto"
#endif

/* sysfs roots used by the CPU temperature collector. Overridable so the
 * collector can be exercised against a fake tree in tests. */
#ifndef SYSBAR_HWMON_DIR
#define SYSBAR_HWMON_DIR "/sys/class/hwmon"
#endif

#ifndef SYSBAR_THERMAL_DIR
#define SYSBAR_THERMAL_DIR "/sys/class/thermal"
#endif

/* Refresh interval in seconds (also used by --once for the sample gap). */
#ifndef TICK_SECONDS
#define TICK_SECONDS 1
#endif

/* 1 GiB in bytes: the "G" unit used by the compact label (1024 based,
 * i.e. the same convention as `df -h`). */
#define SYSBAR_GIB (1024.0 * 1024.0 * 1024.0)

/* ------------------------------------------------------------------------ */
/* Result types                                                             */
/* ------------------------------------------------------------------------ */

/* Network throughput. */
typedef struct {
    gboolean have_rate;   /* FALSE on the very first sample ("--")  */
    gboolean aggregated;  /* TRUE when rates are summed over ifaces */
    double   rx_bps;      /* download, bytes/second                 */
    double   tx_bps;      /* upload, bytes/second                   */
    gchar   *iface;       /* interface name, "ALL", or NULL         */
} SysbarNet;

/* RAM usage. MemTotal / MemAvailable already cover every installed memory
 * module, so this is always the whole machine: no per-DIMM enumeration is
 * needed or even possible. */
typedef struct {
    gboolean available;
    guint64  total_kb;
    guint64  used_kb;
    guint64  avail_kb;     /* MemAvailable, 0 when unknown           */
    double   percent;
} SysbarMem;

/* CPU utilisation + temperature.
 *
 * percent needs two samples (/proc/stat deltas), so `available` stays FALSE for
 * the very first tick and the label prints "CPU N/A" once. Temperature is
 * independent of that: it is a single sysfs read and can be valid immediately. */
typedef struct {
    gboolean available;
    double   percent;      /* 0..100, all cores together              */
    guint    cores;        /* CPU lines seen in /proc/stat            */
    gboolean have_temp;
    double   temp_c;       /* hottest CPU sensor, degrees Celsius     */
    gchar   *temp_source;  /* "k10temp Tctl", "thermal_zone0 (cpu)",… */
} SysbarCpu;

/* GPU utilisation, averaged across every GPU the winning source reports. */
typedef struct {
    gboolean available;
    double   percent;      /* 0..100, averaged across all GPUs       */
    guint    count;        /* number of GPUs the sample covers        */
    gchar   *source;       /* "NVML", "nvidia-smi", "amdgpu", ...    */
} SysbarGpu;

/* Which source the reported wattage comes from. */
typedef enum {
    SYSBAR_PWR_UNKNOWN = 0, /* nothing measurable -> PWR N/A         */
    SYSBAR_PWR_CPU,         /* RAPL package power only               */
    SYSBAR_PWR_GPU,         /* GPU power only                        */
    SYSBAR_PWR_CPU_GPU,     /* RAPL + GPU (approximation)            */
    SYSBAR_PWR_BATTERY      /* battery discharge/charge power        */
} SysbarPowerSource;

/* Power usage (best effort). */
typedef struct {
    SysbarPowerSource source;
    double   watts;          /* value shown in the compact label      */
    gboolean have_cpu;
    double   cpu_watts;
    gchar   *cpu_source;     /* RAPL zone name, e.g. "intel-rapl:0"   */
    gboolean have_gpu;
    double   gpu_watts;
    gchar   *gpu_source;
    gboolean have_battery;
    gint     battery_percent;
    gchar   *battery_status; /* "Discharging", "Charging", ...        */
    gboolean have_battery_watts;
    double   battery_watts;
    gchar   *detail;         /* one-line human readable breakdown     */
} SysbarPower;

/* One filesystem. */
typedef struct {
    gchar   *mount;
    gboolean available;
    guint64  total_bytes;
    guint64  used_bytes;
    guint64  free_bytes;      /* total - used (reserved blocks incl.)  */
    guint64  avail_bytes;     /* unprivileged free (f_bavail)          */
    double   percent_used;
    double   percent_avail;
} SysbarDisk;

/* Collector state + last results.
 *
 * The result members (net/mem/gpu/power/disks) are the public API; the members
 * below the "internal state" marker are private to stats.c and must not be
 * touched by the UI code. */
typedef struct _SysbarStats {
    /* ---- configuration ---- */
    gchar   *iface_hint;      /* NULL = auto                                 */
    gchar   *mounts;          /* comma separated mount list                  */
    gboolean debug;           /* log to stderr                               */

    /* ---- internal state: network ---- */
    gboolean have_prev_net;
    guint64  prev_rx;
    guint64  prev_tx;
    gint64   prev_net_us;

    /* ---- internal state: nvidia-smi fallback ---- */
    gboolean smi_missing;     /* binary not usable                           */
    gint     smi_cooldown;    /* ticks until we try again                    */

    /* ---- internal state: CPU (/proc/stat deltas) ---- */
    gboolean have_prev_cpu;
    guint64  prev_cpu_busy;   /* busy jiffies of the aggregate "cpu" line    */
    guint64  prev_cpu_total;  /* total jiffies of the same line              */

    /* ---- internal state: RAPL ---- */
    gboolean rapl_probed;
    gboolean rapl_warned;
    gchar   *rapl_path;       /* .../energy_uj                               */
    gchar   *rapl_zone;       /* zone name, e.g. "intel-rapl:0"              */
    gboolean rapl_have_prev;
    guint64  rapl_prev_uj;
    gint64   rapl_prev_us;
    gboolean rapl_have_max;
    guint64  rapl_max_uj;     /* max_energy_range_uj (wrap detection)        */

    /* ---- internal state: GPU power scratch (GPU probe -> power) ---- */
    gboolean gpu_watts_valid;
    double   gpu_watts;

    /* ---- results (public) ---- */
    SysbarNet   net;
    SysbarMem   mem;
    SysbarCpu   cpu;
    SysbarGpu   gpu;
    SysbarPower power;
    GPtrArray  *disks;        /* SysbarDisk* */
} SysbarStats;

/* ------------------------------------------------------------------------ */
/* API                                                                      */
/* ------------------------------------------------------------------------ */

/* Create a collector. `iface_hint` may be NULL/"" (auto), a name, or "all";
 * `mounts` may be NULL/"" (use STORAGE_MOUNTS). `debug` enables stderr
 * diagnostics. Returns a non-NULL object. */
SysbarStats *sysbar_stats_new(const gchar *iface_hint,
                              const gchar *mounts,
                              gboolean     debug);

/* Sample every source once. Cheap (a few small reads, at most one short
 * child process on the nvidia-smi fallback path) and never blocks
 * indefinitely. Safe to call every second. */
void sysbar_stats_update(SysbarStats *st);

/* Release the collector and every string it owns. */
void sysbar_stats_free(SysbarStats *st);

/* ------------------------------------------------------------------------ */
/* Formatting helpers (write into `buf`, return `buf`)                      */
/* ------------------------------------------------------------------------ */

/* Human readable throughput. compact=TRUE -> "1.2M", FALSE -> "1.2 MB/s". */
const gchar *sysbar_fmt_rate(double bps, gboolean compact, gchar *buf, gsize buflen);

/* Size in GiB without the unit: "6.2" or "465". */
const gchar *sysbar_fmt_gb(guint64 bytes, gchar *buf, gsize buflen);

/* Size with its unit, in GiB or TiB: "465G", "0.5T", "2.2T". Pass tib=TRUE to
 * force TiB, FALSE for GiB. */
const gchar *sysbar_fmt_size(guint64 bytes, gboolean tib, gchar *buf, gsize buflen);

/* Wattage: approximate=TRUE -> "~180W", else "12.3W". */
const gchar *sysbar_fmt_watts(double watts, gboolean approximate, gchar *buf, gsize buflen);

#endif /* SYSBAR_STATS_H */
