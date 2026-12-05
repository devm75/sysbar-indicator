# Classic confinement request for `sysbar-indicator`

The Snap Store rejected revision 1 with:

```
(NEEDS REVIEW) confinement 'classic' not allowed. If your snap needs classic
confinement to function, please make a request for this snap to use classic by
creating a new topic in the forum using the 'classic-confinement' category
lint-snap-v2_confinement_classic

confinement 'classic' not allowed with plugs/slots
lint-snap-v2_confinement_classic_with_interfaces
```

The second error was a manifest bug and is fixed (classic snaps must not declare
`plugs:`). The first needs a manual request — post the text below as a new topic:

* Category: **store-requests → classic-confinement**
  <https://forum.snapcraft.io/c/store-requests/classic-confinement/26>
* Title: `Classic confinement request: sysbar-indicator (GNOME top-bar system monitor)`

---

## Forum post (copy/paste)

### Snap name
`sysbar-indicator` — <https://github.com/devm75/sysbar-indicator>

### What it does
An always-on GNOME top-bar indicator showing network throughput, RAM, GPU
utilisation, power draw and filesystem usage in one label, refreshed every
second, with full details in the tooltip and menu. Written in C11 with GTK3 +
libayatana-appindicator3. Read-only: no network access, no telemetry, no root,
no privileged operations.

### Why classic confinement is required
1. **Network** — reads `/proc/net/dev` and `/proc/net/route` for per-interface
   64-bit counters and the default route.
2. **RAM** — reads `/proc/meminfo`.
3. **GPU** — reads `gpu_busy_percent` and `hwmon/*/power1_average` under
   `/sys/class/drm/card*/device/` (amdgpu), the Intel i915/Xe GT frequency
   nodes, and executes the **host's `nvidia-smi`** (or NVML when built with
   libnvidia-ml) for NVIDIA utilisation and power draw. A strictly confined snap
   can neither see those host `/sys` nodes nor execute a host binary.
4. **Power** — reads `/sys/class/powercap/*/energy_uj` (RAPL package power) and
   `/sys/class/power_supply/BAT*` (laptop battery).
5. **Storage** — calls `statvfs()` on host mount points such as `/`, `/home` or
   `/mnt/models`. Inside a strict snap, `/` is the base snap and host mounts are
   not visible, so the metric would report meaningless numbers.
6. It writes nothing outside its own temporary files, opens no sockets and never
   asks for root.

A strict variant is technically possible and documented upstream, but it degrades
GPU to “N/A” on NVIDIA, power to “N/A” on desktops and disk to `$HOME` only,
which defeats the purpose of a system monitor.

### Additional
* Upstream: <https://github.com/devm75/sysbar-indicator> (MIT)
* The snap declares no plugs/slots (correct for classic).
* Happy to answer questions or adjust the implementation if a narrower
  interface-based approach is preferred.

---

## After the request is approved

1. The store team grants classic confinement for the snap name (usually a few
   working days; follow the thread).
2. Publish a new revision so the automated review runs again (re-uploading the
   identical `.snap` creates no new revision, so bump the version):
   ```bash
   # bump in three places: CMakeLists.txt (project VERSION),
   # snap/snapcraft.yaml (version:) and the metainfo <release> entry
   git commit -am "release: 1.0.1"
   git tag -a v1.0.1 -m "sysbar-indicator 1.0.1" && git push origin main --tags
   ```
3. `snap-release.yml` builds and uploads revision 2 automatically; it should now
   pass automated review and land in `stable`.
4. Verify:
   ```bash
   snapcraft revisions sysbar-indicator
   snapcraft status sysbar-indicator
   snap info sysbar-indicator
   ```

Alternatively, ask the reviewers in the forum thread to re-review revision 1
instead of uploading a new one.
