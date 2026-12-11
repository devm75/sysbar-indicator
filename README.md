# sysbar-indicator

A tiny **always-on system monitor for the GNOME top bar**, written in **C11**
with **GTK3 + Ayatana AppIndicator3** (StatusNotifierItem). It works on
**Wayland and X11** sessions, needs **no root at runtime**, opens **no window**
and touches the network **not at all** — it only reads `/proc`, `/sys` and
runs `statvfs()` once per second.

```
↓ 1.2M ↑ 0.3M  |  RAM 6.2/16G 39%  |  CPU 23% 48°C  |  GPU 23%  |  PWR ~180W  |  DSK 120/465G 26%
```

* **Network** — download/upload throughput (B/s … GB/s) from `/proc/net/dev`
* **RAM** — used/total in GB + percent from `/proc/meminfo`
* **CPU** — load percent from `/proc/stat` and die temperature from
  `coretemp`/`k10temp` (hwmon) or the thermal zones; `CPU 23% 48°C`, or
  `CPU 23%` when no sensor answers, or `CPU N/A`
* **GPU** — percent busy (NVIDIA NVML → `nvidia-smi` → amdgpu → i915/Xe → `N/A`),
  averaged across every GPU; GPU power is summed across every GPU
* **Power** — watts drawn (CPU RAPL + GPU power → battery fallback → `N/A`)
* **Storage** — used/total in GB + percent via `statvfs()` (auto-detects every
  mounted local drive; configurable list)

Every source degrades gracefully: if something is missing, unreadable or
root-only, the field shows `N/A` and the process keeps running.

---

## 1. Install the build dependencies (Ubuntu 26.10 "Stonking Stingray")

```bash
sudo apt update
sudo apt install build-essential cmake pkg-config \
                 libgtk-3-dev libayatana-appindicator3-dev libglib2.0-dev
```

Optional, only if you have an NVIDIA GPU and want to avoid spawning
`nvidia-smi` once per second (gives NVML-based GPU utilisation **and** power):

```bash
sudo apt install libnvidia-ml-dev
```

Notes for 26.10:

* `libglib2.0-dev` pulls in `libgio-2.0-dev`, which now carries the actual
  GLib headers.
* `libayatana-appindicator3-dev` provides pkg-config name
  `ayatana-appindicator3-0.1`, header
  `<libayatana-appindicator/app-indicator.h>` and version **0.5.94**.
  The CMake build also falls back to the old `appindicator3-0.1` name.
* Nothing X11-specific is used; the same binary runs on a Wayland session.

## 2. Build

```bash
cmake -B build
cmake --build build
```

The binary is `build/sysbar-indicator`, compiled with
`-std=gnu11 -Wall -Wextra -Werror` — the build is expected to be completely
warning-free.

Useful CMake options (bake non-defaults into the binary):

```bash
cmake -B build -DSYSBAR_NET_IFACE=wlp8s0 -DSYSBAR_STORAGE_MOUNTS="/,/home"
```

## 3. Run

```bash
./build/sysbar-indicator            # start the indicator (stays in foreground)
./build/sysbar-indicator --once      # print one snapshot to stdout, no GUI
./build/sysbar-indicator --debug     # + diagnostics on stderr
./build/sysbar-indicator --help
```

### Install from a GitHub release (no store, no PPA)

Every tag publishes three assets on the
[releases page](https://github.com/devm75/sysbar-indicator/releases):

| Asset | Install |
|---|---|
| `sysbar-indicator_<ver>_amd64.deb` | `sudo apt install ./sysbar-indicator_1.1.0_amd64.deb` |
| `sysbar-indicator-<ver>-x86_64.tar.gz` | `tar xzf …tar.gz && cd sysbar-indicator-* && ./install.sh` (per-user, no root) or `sudo ./install.sh --system` |
| `sysbar-indicator_<ver>_amd64.snap` | `sudo snap install --dangerous --classic ./sysbar-indicator_1.1.0_amd64.snap` (optional; the store is not used) |

The tarball's `install.sh` understands `--prefix DIR`, `--system`,
`--no-autostart`, `--uninstall` and prints what it did. Uninstall the `.deb`
with `sudo apt remove sysbar-indicator`.

Install from a local build:

```bash
sudo cmake --install build                     # /usr/local
# or, unprivileged:
cmake --install build --prefix ~/.local

# and to produce the release assets yourself:
cmake --build build --target package           # build/*.deb, build/*.tar.gz
```

## 4. Keep it running: autostart

The shipped `sysbar-indicator.desktop` is an autostart entry
(`NoDisplay=true`, `X-GNOME-Autostart-enabled=true`). Installed packages ship it
as a *template* (they never enable autostart silently):

```bash
# per user (recommended)
mkdir -p ~/.config/autostart
cp sysbar-indicator.desktop ~/.config/autostart/          # from the git checkout
# after a package install:
cp /usr/share/sysbar-indicator/sysbar-indicator.desktop ~/.config/autostart/

# or for every user
sudo cp /usr/share/sysbar-indicator/sysbar-indicator.desktop /etc/xdg/autostart/
```

The tarball's `install.sh` does the per-user copy for you (skip it with
`--no-autostart`).

Log out/in (or start it once by hand) and the label appears next to the
Wi-Fi / battery / system indicators.

Alternatively, a systemd **user** unit (`~/.config/systemd/user/sysbar-indicator.service`):

```ini
[Unit]
Description=Sysbar system monitor (GNOME top bar)
PartOf=graphical-session.target
After=graphical-session.target

[Service]
Type=simple
ExecStart=%h/.local/bin/sysbar-indicator
Restart=on-failure
RestartSec=5

[Install]
WantedBy=graphical-session.target
```

```bash
systemctl --user daemon-reload
systemctl --user enable --now sysbar-indicator.service
```

The process handles `SIGINT`/`SIGTERM` (and the **Quit** menu entry) by
quitting the GTK main loop and freeing everything it allocated.

---

## 5. GNOME / AppIndicator note

Ubuntu ships `gnome-shell-extension-appindicator` and enables it by default, so
StatusNotifierItem indicators appear in the top bar (right of the system
indicators). If you are on a stock GNOME that disabled it:

```bash
sudo apt install gnome-shell-extension-appindicator
gnome-extensions enable appindicatorsupport@rgcjonas.gmail.com
# then log out / log in (Wayland cannot restart the shell in place)
```

The text next to the icon comes from `app_indicator_set_label()`, together with
a fixed-width *guide* string
(`↓ 9999M ↑ 9999M  |  RAM 99/99G 99%  |  GPU 99%  |  PWR ~999W  |  DSK 9999/9999G 99%`)
so the top bar does not jump when the numbers grow. The full-precision
breakdown is set as the indicator **title** (GNOME shows it as a tooltip) and
in the right-click menu; indicators built against libayatana ≥ 0.6 also get a
native StatusNotifierItem tooltip (KDE/Plasma, waybar, …).

If your shell build refuses to render labels, the tooltip/title and the menu
still work, and you can verify the numbers with `sysbar-indicator --once`.

## 6. GPU & CPU sources — notes

Tried in this order, first hit wins:

| Source | Utilisation | Power | Notes |
|---|---|---|---|
| NVIDIA **NVML** (build-time optional) | `nvmlDeviceGetUtilizationRates` | `nvmlDeviceGetPowerUsage` (mW→W) | needs `libnvidia-ml-dev` at build time; cheapest, no child process |
| `nvidia-smi` | `--query-gpu=utilization.gpu` | `--query-gpu=power.draw` | one combined child process per tick (~50–100 ms), retried only every 60 s when absent |
| AMD **amdgpu** sysfs | `/sys/class/drm/card*/device/gpu_busy_percent` | `.../hwmon/hwmon*/power1_average` (µW→W) | no extra packages |
| Intel **i915/Xe** sysfs | `gt_cur_freq_mhz` / `gt_RP0_freq_mhz`, or `tile0/gt0/freq0/act_freq` / `max_freq` | – | utilisation is approximated by GT clock; Intel has no `gpu_busy_percent` |
| none | `GPU N/A` | – | still runs |

Each source scans **all** GPUs of its kind and combines them: the busy
percentage is the average across every GPU, power is the sum of every GPU's
draw, and the tooltip/menu reports the GPU count when more than one is present.
RAM needs no equivalent step — `/proc/meminfo` already reports the whole
system's installed memory, so it is always automatically detected.

### CPU load and temperature

Load is the aggregate `cpu` line of `/proc/stat`: `percent = Δ(busy) / Δ(total)`,
where idle = `idle + iowait`. The first tick has no delta, so it shows
`CPU N/A` for one second, and a counter reset can never produce a negative rate.

Temperature is read in this order, first hit wins:

| Source | Path | Notes |
|---|---|---|
| `coretemp` (Intel), `k10temp`/`zenpower`/`k8temp` (AMD), `cpu_thermal`/`soc_thermal` (ARM) | `/sys/class/hwmon/hwmon*/temp*_input` | hottest sensor of those drivers; the `temp*_label` (e.g. `Tctl`) is shown in the tooltip |
| **thermal zones** | `/sys/class/thermal/thermal_zone*/temp` | only zones whose `type` mentions cpu/soc/tsens/apc/cluster/core/x86_pkg_temp; battery, charger, GPU, modem and display zones are ignored |
| none | – | label shows `CPU 23%` without a temperature, never a fake 0 °C |

Values below 1 °C or above 200 °C are rejected (drivers report 0 for an unfitted
sensor). No root needed; on a few locked-down kernels the sysfs files are
unreadable and the label simply omits the °C part.

## 7. Power sources — read this before trusting the numbers

**A desktop has no wall-power sensor.** What is shown is the *best available*
component power, never the total plug draw:

1. **CPU package power (RAPL)** — `/sys/class/powercap/intel-rapl:0/energy_uj`
   (or `amd-rapl:0`); watts = ΔµJ / Δt / 10⁶. Sub-zones (`intel-rapl:0:0`) are
   deliberately ignored to avoid double counting, and counter wrap at
   `max_energy_range_uj` is handled.
   **Caveat: `energy_uj` is mode `0400` on most kernels, i.e. root-only.**
   Then RAPL is simply unavailable → `N/A`, no error, no crash. If you want it:
   `sudo chmod a+r /sys/class/powercap/intel-rapl:0/energy_uj` (not persistent;
   a udev rule is needed for a permanent fix).
2. **GPU power draw** — NVML / `nvidia-smi` / amdgpu hwmon (no root needed).
3. **Estimate** — CPU + GPU are summed and labelled `PWR ~NNW`.
   This excludes fans, disks, RAM, VRM and PSU losses: it is **not** wall power.
4. **Laptop battery fallback** — `/sys/class/power_supply/BAT*/power_now`
   (µW→W), else `current_now * voltage_now` (µA·µV→W). The label then becomes
   `BAT 87% 12W`; `capacity` and `status` (Charging/Discharging/Full) are shown
   in the tooltip and menu.
5. Otherwise `PWR N/A`.

The tooltip/menu always tells you which source was used, e.g.
`CPU 35.2 W (intel-rapl:0) + GPU 120.4 W (NVML) = ~155.6 W estimate (...)`
or `GPU 17.8 W (nvidia-smi) only; CPU power unreadable (RAPL is root-only…)`.

## 8. Configuring the metrics

Three ways, most specific first:

```bash
# 1) command line (per run)
sysbar-indicator --iface wlp8s0 --mounts "/,/home"

# 2) environment
SYSBAR_IFACE=all SYSBAR_MOUNTS="/,/mnt/models" SYSBAR_DEBUG=1 sysbar-indicator

# 3) baked in at compile time
cmake -B build -DSYSBAR_NET_IFACE=wlp8s0 -DSYSBAR_STORAGE_MOUNTS="/,/home"
# equivalent raw defines: -DNET_IFACE='"wlp8s0"' -DSTORAGE_MOUNTS='"/,/home"'
```

* **Interface selection** (`--iface`, default auto): configured interface →
  interface used on the previous tick → interface of the default route in
  `/proc/net/route` (destination `00000000`, lowest metric) → first
  non-loopback interface → sum of all non-loopback interfaces (`ALL`).
  `--iface all` forces the aggregate. `lo` is always skipped, deltas are
  clamped so counter resets never produce negative rates, and the very first
  sample shows `--`.
* **Storage mounts** (`--mounts`, default `auto`): by default every mounted
  local block device is discovered from `/proc/mounts` (virtual, network and
  snap loop mounts are skipped, and one entry per device is kept) and their
  totals are summed in the bar; the tooltip/menu still lists each one. Pass a
  comma-separated list of mount points to report exactly those instead.
  Nonexistent or unmounted paths are skipped (`DSK N/A`) — no warning spam.
  Units are `G` = GiB (1024³) and, from 1000 GiB upward, `T` = TiB, so a large
  disk shows `0.5T/2.2T` instead of `543G/2290G` (both numbers share one unit).

## 9. What the label contains

Segments are separated by `  |  ` — two spaces on each side of the bar — so
every field reads as its own group while the whole label still fits comfortably
in the top bar:

```
↓ 1.2M ↑ 0.3M  |  RAM 6.2/16G 39%  |  CPU 23% 48°C  |  GPU 23%  |  PWR ~180W  |  DSK 120/465G 26%
```

| Segment | Meaning | Fallback |
|---|---|---|
| `↓ …  ↑ …` | download / upload throughput (one space inside the pair) | `↓ -- ↑ --` until a first delta exists |
| `RAM used/totalG %` | `MemTotal − MemAvailable` | `RAM N/A` |
| `CPU % °C` | busy jiffies from `/proc/stat` + hottest CPU sensor | `CPU 23%` without a sensor, `CPU N/A` on the first tick |
| `GPU %` | GPU busy | `GPU N/A` |
| `PWR ~W` / `BAT % W` | CPU+GPU estimate, or battery power | `PWR N/A` |
| `DSK used/total %` | sum of all detected drives (GiB, TiB past 1000 GiB) | `DSK N/A` |

The separator lives in exactly one place — `#define SYSBAR_LABEL_SEP "  |  "`
in `src/main.c` — and `SYSBAR_LABEL_GUIDE` is assembled from the same macro, so
widening it (for example to `"   |   "`) keeps the reserved width, and with it
the stable layout, in sync automatically.

Refresh interval: `TICK_SECONDS` (1 s) via `g_timeout_add_seconds()`.
If you need a slower cadence, build with `-DSYSBAR_TICK_SECONDS=2`.

## 10. Troubleshooting

```bash
# are the dev packages + pkg-config names visible?
pkg-config --modversion gtk+-3.0 ayatana-appindicator3-0.1
pkg-config --cflags ayatana-appindicator3-0.1

# is the indicator host running? (needs a session bus)
gnome-extensions list | grep -i appindicator     # or: gnome-extensions info appindicatorsupport@rgcjonas.gmail.com
busctl --user list | grep -i StatusNotifierWatcher

# what does the app itself see?
./build/sysbar-indicator --once --debug

# network counters
cat /proc/net/dev ; cat /proc/net/route

# power
cat /sys/class/powercap/*/energy_uj          # Permission denied => root-only
cat /sys/class/powercap/intel-rapl:0/max_energy_range_uj
ls /sys/class/power_supply                   # BAT0.. on laptops
cat /sys/class/power_supply/BAT0/power_now

# gpu
nvidia-smi --query-gpu=utilization.gpu,power.draw --format=csv,noheader,nounits
ls /sys/class/drm/card*/device/gpu_busy_percent
ls /sys/class/drm/card*/device/hwmon/*/power1_average

# storage
df -h / /home ; stat -f -c '%S %b %a %f' /
```

Symptom → cause:

* *Nothing appears in the top bar* — the AppIndicator shell extension is not
  enabled (section 5), or you are not in a graphical session with
  `DBUS_SESSION_BUS_ADDRESS` set.
* *Icon but no text* — the shell extension does not render labels on your
  build; the title tooltip and menu still work, `--once` proves the data.
* *`GPU N/A`* — no NVML/`nvidia-smi`/amdgpu/i915 source (VM, or a driver
  without sysfs counters).
* *`CPU N/A`* — `/proc/stat` unreadable (very unusual); it also appears for the
  first second, because a rate needs two samples.
* *`CPU 23%` without a °C value* — no CPU hwmon driver and no thermal zone
  matched. Check what exists:
  `grep . /sys/class/hwmon/*/name /sys/class/thermal/thermal_zone*/type 2>/dev/null`
  and `cat /sys/class/hwmon/hwmon*/temp*_input`. Virtual machines often expose
  no die sensor at all.
* *Temperature looks 10 °C too high* — AMD's `Tctl` carries the vendor offset;
  that is what the driver reports, not a bug here.
* *`PWR N/A`* — RAPL is root-only and there is no GPU power sensor nor a
  battery.
* *`DSK N/A`* — no mounted local block device was found in this namespace
  (e.g. a flatpak/snap sandbox or an unmounted `/mnt/models`).
* *Build fails on `app_indicator_set_*`* — either the `-dev` package is
  missing or a different pkg-config name is used; the CMake file already
  falls back to `appindicator3-0.1`.
* *`libayatana-appindicator-WARNING **: … is deprecated`* printed once on
  stderr at startup — harmless: libayatana-appindicator 0.5.94 (the version in
  26.10) announces that upstream now prefers `libayatana-appindicator-glib`.
  The GTK3 API used here is still the supported one for GTK3 applications.
  Redirect stderr if it bothers you: `sysbar-indicator 2>/dev/null`.

## 11. Applying a source change (rebuild + restart)

The running process keeps executing the *old* binary image even after the file
is replaced, so a changed `src/*.c` needs a rebuild **and** a restart:

```bash
cd ~/Desktop/Ubuntu_Performance_info
cmake --build build                       # incremental: only changed files recompile
./build/sysbar-indicator --once           # sanity-check the new output first
pkill -f -x './build/sysbar-indicator'    # SIGTERM is handled gracefully (or menu → Quit)
setsid ./build/sysbar-indicator >/tmp/sysbar.log 2>&1 &
pgrep -af -x './build/sysbar-indicator'   # expect exactly one instance
```

Notes:

* `pkill sysbar-indicator` / `pkill -x sysbar-indicator` fails ("pattern …
  longer than 15 characters") because the kernel truncates process names;
  use `-f` (match the full command line) — with `-x` so it cannot match your
  own shell.
* Two instances = two identical labels in the bar; kill the older PID
  (`ps -eo pid,lstart,args | grep '[s]ysbar-indicator'`).
* Installed system-wide? Re-run the install step too:
  `sudo cmake --install build` (or `cmake --install build --prefix ~/.local`).
* Using the autostart entry or the systemd user unit? They pick up the new
  binary automatically on the next login / `systemctl --user restart
  sysbar-indicator`.

## 12. Packaging as a proper application

An "app" — something the desktop, App Center or the Snap Store can identify —
needs four things, all of which now live in `data/`:

| File | Purpose |
|---|---|
| `data/io.github.devm75.SysbarIndicator.desktop` | visible application entry (`Exec=sysbar-indicator`, `Icon=io.github.devm75.SysbarIndicator`) |
| `data/io.github.devm75.SysbarIndicator.svg` | app/store icon (hicolor, scalable) |
| `data/io.github.devm75.SysbarIndicator.metainfo.xml` | AppStream metadata: summary, description, licence, categories, release notes (App Center and the Snap Store page read this) |
| `sysbar-indicator.desktop` | separate **autostart** entry (`NoDisplay=true`) so it runs at login |

Install layout after `sudo cmake --install build` (prefix `/usr/local`):

```
bin/sysbar-indicator
share/applications/io.github.devm75.SysbarIndicator.desktop
share/icons/hicolor/scalable/apps/io.github.devm75.SysbarIndicator.svg
share/metainfo/io.github.devm75.SysbarIndicator.metainfo.xml
share/sysbar-indicator/sysbar-indicator.desktop        (autostart template)
```

Refresh the desktop caches after a manual install (usually not required):

```bash
sudo update-desktop-database /usr/local/share/applications
sudo gtk-update-icon-cache -f -t /usr/local/share/icons/hicolor
sudo appstreamcli refresh --source=os --force 2>/dev/null || true
```

**One identity to set:** the app id is `io.github.devm75.SysbarIndicator`. If
your GitHub handle is not `devm75`, rename it everywhere in one go:

```bash
cd ~/Desktop/Ubuntu_Performance_info
OLD=devm75 NEW=yourhandle

# 1) rename the three data/ files
for f in data/*io.github."$OLD".*; do mv "$f" "${f/$OLD/$NEW}"; done

# 2) update every reference (desktop Icon=, metainfo id/developer/URLs,
#    CMakeLists SYSBAR_APP_ID, snapcraft common-id/desktop, pick_icon(), README)
grep -rlZ "$OLD" --exclude-dir=build --exclude-dir=.git . \
  | xargs -0 sed -i "s/io\.github\.$OLD/io.github.$NEW/g; s/github\.com\/$OLD/github.com\/$NEW/g; s/\"$OLD\"/\"$NEW\"/g"

cmake --build build          # rebuild: the id is used by pick_icon()
```

Expected validator output (both here and in CI):

* `appstreamcli validate` → **successful**; with `--pedantic` it also mentions
  `cid-contains-uppercase-letter`, which is normal for desktop-style CamelCase
  IDs (`org.gnome.Builder` has the same note) and can be ignored.
* `desktop-file-validate` → silent, exit 0.

## 13. Publishing on GitHub

```bash
cd ~/Desktop/Ubuntu_Performance_info
git init -b main
git add .
git commit -m "sysbar-indicator 1.0.0: GNOME top-bar system monitor"

# option A: GitHub CLI (recommended)
sudo apt install gh          # or https://cli.github.com
gh auth login
gh repo create sysbar-indicator --public --source=. --remote=origin --push

# option B: plain git
git remote add origin git@github.com:devm75/sysbar-indicator.git
git push -u origin main
```

Then tag the first release — the tag triggers the Snap workflow, which builds
the snap, smoke-tests it, uploads it to the Snap Store and attaches it to the
GitHub release:

```bash
git tag -a v1.0.0 -m "sysbar-indicator 1.0.0"
git push origin v1.0.0
gh release create v1.0.0 --generate-notes      # optional: nicer release page
```

What CI does (`.github/workflows/`):

* `ci.yml` — on every push/PR: builds on Ubuntu 22.04 + 24.04 with
  `-Wall -Wextra -Werror`, runs `sysbar-indicator --once` as a smoke test,
  validates the desktop entry and the AppStream metadata, uploads the binary.
* `release.yml` — on `v*` tags: builds `.deb` + `.tar.gz` (with
  `install.sh` inside), smoke-tests the binary, verifies the `.deb` metadata,
  builds an optional `.snap` and **attaches all of them to the GitHub
  release**. Nothing is uploaded to the Snap Store (the publish step is
  commented out and gated behind a store credential).

Repository housekeeping worth doing once: description ("Always-on network /
RAM / GPU / power / disk indicator for the GNOME top bar"), topics
`gnome`, `gtk3`, `appindicator`, `system-monitor`, `c`, `ubuntu`, and
*Settings → Actions → General → Workflow permissions: read and write*.

## 14. Snap Store (optional — currently not used)

**Distribution decision:** this project ships **GitHub release assets only**
(`.deb`, `.tar.gz`, and a prebuilt `.snap` you can install manually with
`snap install --dangerous --classic`). The Snap Store is deliberately not used,
because `confinement: classic` requires a manual, per-name approval from
Canonical and adds a review round-trip for every release.

If you ever want the store listing, everything needed is in this repo — the
manifest, the icon/metainfo and the request text. The steps below are the
reference. `snap/snapcraft.yaml` is `confinement: classic` because a system
monitor must read `/proc/net/dev`, `/proc/meminfo`, `/sys/class/drm/*`,
`/sys/class/powercap/*`, `statvfs()` of arbitrary mounts and call `nvidia-smi` —
none of which a strictly confined snap can do completely.

```bash
sudo snap install snapcraft --classic
snapcraft login
snap info sysbar-indicator          # is the name still free?
snapcraft register sysbar-indicator # global and permanent; pick another if taken

# build + test locally
snapcraft pack                                    # sysbar-indicator_1.0.0_amd64.snap
sudo snap install --dangerous --classic ./sysbar-indicator_1.0.0_amd64.snap
sysbar-indicator --once
sudo snap remove sysbar-indicator

# publish
snapcraft upload --release=stable ./sysbar-indicator_1.0.0_amd64.snap
snapcraft status sysbar-indicator
```

* **`Store operation failed: - user-not-ready: Developer has not signed
  agreement`** — accept the Developer Programme Agreement once, while logged
  in with the same Ubuntu One account: <https://snapcraft.io/account/agreement>
  → tick *"I agree to the terms and privacy notice"* → **Continue**. Afterwards
  `snapcraft whoami` shows a real `id:` (not `None`) and registration works.
* **`Store operation failed: - resource-not-found: Snap not found for the given
  snap name`** — you ran `snapcraft export-login --snaps=<name>` or
  `snapcraft upload` before the name was granted. Order is: agreement →
  `snapcraft register` → (review) → `export-login` → upload.
* **Name registration is manually reviewed** (since 2024, the store asks for a
  comment describing the snap and replies within ~2 working days). The CLI
  prompt *"Would you say that MOST users will expect '<name>' to come from
  you?"* is part of that request; you can also submit it at
  <https://dashboard.snapcraft.io/register-snap/>. Nothing is published until
  the name is granted.
* **Classic-confinement review** is a *second*, separate approval that starts
  when you upload a revision, so budget a few more days after name approval.
  In the "reason for classic confinement" field paste something like:
  *"Reads /proc/net/dev, /proc/meminfo, /sys/class/drm, /sys/class/powercap and
  arbitrary mount points, and executes the host's nvidia-smi, to display system
  metrics. No privileged operations, no network access."*
* **Store listing:** <https://dashboard.snapcraft.io> → your snap → add
  screenshots (≥ 1280×720), choose the category *System*, set contact and
  licence (MIT), and reuse the description from `snapcraft.yaml`.
* **Automation:** create a scoped store credential and store it as the
  `SNAPCRAFT_STORE_CREDENTIALS` secret in GitHub:

  ```bash
  snapcraft export-login --snaps=sysbar-indicator \
      --acls=package_push --channels=stable login.txt
  gh secret set SNAPCRAFT_STORE_CREDENTIALS < login.txt && rm login.txt
  ```

* **Test in `candidate` first:** `snapcraft upload --release=candidate …`, check
  with `sudo snap install --candidate sysbar-indicator`, then
  `snapcraft release sysbar-indicator <revision> stable`.
* **Version bumps:** update `version:` in `snap/snapcraft.yaml` (or switch it to
  `version: git` so it follows the git tag) and add a
  `<release version="…" date="…">` block to the metainfo.

### If the store rejects classic confinement

Revision 1 of this snap can be expected to fail automated review with:

```
(NEEDS REVIEW) confinement 'classic' not allowed ...
  lint-snap-v2_confinement_classic
confinement 'classic' not allowed with plugs/slots
  lint-snap-v2_confinement_classic_with_interfaces
```

* The **second** one is a manifest bug: a classic snap must not declare
  `plugs:`/`slots:` (it already runs without a sandbox). Keep the interface
  list empty in `snapcraft.yaml` — that is the current state of this repo.
* The **first** needs a human decision: file a request in the forum's
  `classic-confinement` category
  (<https://forum.snapcraft.io/c/store-requests/classic-confinement/26>) and
  explain the technical need. A ready-to-paste request plus an
  after-approval checklist lives in
  [`docs/classic-confinement-request.md`](docs/classic-confinement-request.md).

Approval is per snap name and usually takes a few working days; afterwards
publish a new revision (bump the version, since re-uploading an identical
`.snap` creates no new revision) and it passes automated review.

### Autostart with the snap

snapd's `autostart:` key does **not** ship a desktop file: it matches a file the
*application* writes to `$SNAP_USER_DATA/.config/autostart`. Until the app grows
an `--install-autostart` option (see the roadmap), enable it with:

```bash
mkdir -p ~/.config/autostart
printf '%s\n' \
  '[Desktop Entry]' \
  'Type=Application' \
  'Name=Sysbar Indicator' \
  'Exec=snap run sysbar-indicator' \
  'NoDisplay=true' \
  'X-GNOME-Autostart-enabled=true' \
  > ~/.config/autostart/sysbar-indicator.desktop
```

### Re-running a release workflow (store steps are disabled)

`release.yml` runs on tags and on demand; nothing is uploaded to the store, so a
run can only fail on the build or the `.deb` verification:

```bash
gh run list --workflow=release.yml
gh rerun <run-id> --failed          # or: gh workflow run release.yml
```

### Strict-confinement variant (broader installability)

Replace the confinement block of `snap/snapcraft.yaml` with:

```yaml
confinement: strict
apps:
  sysbar-indicator:
    command: usr/bin/sysbar-indicator
    desktop: usr/share/applications/io.github.devm75.SysbarIndicator.desktop
    extensions: [ gnome ]
    plugs: [ desktop, home, network-observe, system-observe, hardware-observe ]
parts:
  sysbar-indicator:
    plugin: cmake
    source: .
    build-packages: [ build-essential, pkg-config, libgtk-3-dev,
                      libayatana-appindicator3-dev, libglib2.0-dev ]
    stage-packages: [ libayatana-appindicator3-1 ]
```

Trade-offs: no `nvidia-smi`/NVML inside the sandbox (`GPU N/A` on NVIDIA), no
RAPL exposure (`PWR N/A` on desktops), and `statvfs()` limited to `$HOME` plus
exposed paths. AMD/Intel GPU sysfs keeps working via `hardware-observe`.


### Other channels (optional)

* **PPA + `.deb`** — the classic Ubuntu route: add `debian/` packaging (or use
  `checkinstall`/`dpkg-buildpackage`), upload to a Launchpad PPA. It then shows
  up in `apt` and in App Center as an apt application. Best when you want the
  binary installed system-wide with normal package management.
* **Flathub** — the widest app-store reach on Linux. It needs a different
  sandbox (`org.gnome.Platform` runtime + `--filesystem=/proc,/sys:ro` style
  overrides), so treat it like the strict-snap variant above.

## 15. Files

```
CMakeLists.txt                                    build + install rules (C11, -Werror)
LICENSE                                           MIT
src/main.c                                        GTK3/AppIndicator UI, label, CLI
src/stats.h                                       data structures, tunables, formatting
src/stats.c                                       collectors: net, mem, cpu, gpu, power, storage
tools/test_cpu.sh                                 CPU collector test on a fake sysfs tree
tools/cpu_test.c                                  the harness test_cpu.sh compiles
data/io.github.devm75.SysbarIndicator.desktop     application entry (visible)
data/io.github.devm75.SysbarIndicator.svg         icon (hicolor, scalable)
data/io.github.devm75.SysbarIndicator.metainfo.xml AppStream metadata
sysbar-indicator.desktop                          autostart entry (NoDisplay=true)
snap/snapcraft.yaml                               Snap packaging (classic, optional)
packaging/install.sh                              tarball installer (--system/--uninstall)
docs/classic-confinement-request.md               store request text + checklist
.github/workflows/ci.yml                          build + metadata validation
.github/workflows/release.yml                     .deb/.tar.gz/.snap → GitHub release
.gitignore                                        build/, *.snap, parts/, stage/, prime/
README.md                                         this file
```

## 16. Verification (copy & paste)

```bash
sudo apt install build-essential cmake pkg-config \
                 libgtk-3-dev libayatana-appindicator3-dev libglib2.0-dev
cmake -B build
cmake --build build                      # zero warnings, -Werror enforced
./build/sysbar-indicator --once           # one snapshot on stdout
./tools/test_cpu.sh                       # CPU collector vs a fake sysfs tree
./build/sysbar-indicator                  # live in the top bar; Quit via menu or Ctrl-C

# packaging sanity checks
desktop-file-validate data/io.github.devm75.SysbarIndicator.desktop
desktop-file-validate sysbar-indicator.desktop
appstreamcli validate --no-net data/io.github.devm75.SysbarIndicator.metainfo.xml

# snap (optional, installs snapcraft first)
sudo snap install snapcraft --classic
snapcraft pack && sudo snap install --dangerous --classic ./*.snap

# release assets exactly as CI builds them
cmake --build build --target package
dpkg-deb -I build/*.deb && dpkg-deb -c build/*.deb
tar tzf build/*.tar.gz | head
```

## 17. License

MIT — see `LICENSE`. The AppStream metadata file is CC0-1.0, as required for
its `<metadata_license>` field.

