#!/bin/sh
# Verify the CPU temperature collector without touching the real sysfs:
# build stats.c three times against fake hwmon / thermal trees.
#
#   tools/test_cpu.sh
#
# Expected: hwmon -> k10temp Tctl 60.0 (nvme ignored)
#           thermal -> thermal_zone0 (x86_pkg_temp) 52.0 (battery/gpu/0 ignored)
#           none -> have_temp=0
set -eu
cd "$(dirname "$0")/.."

FAKE="${TMPDIR:-/tmp}/sysbar-fakehw"
CC="${CC:-cc}"
CFLAGS="-std=gnu11 -O1 -Wall -Wextra -Werror -Isrc $(pkg-config --cflags glib-2.0)"
LIBS="$(pkg-config --libs glib-2.0)"

rm -rf "$FAKE"
mkdir -p "$FAKE"

mk() { # mk DIR FILE CONTENT
    printf '%s\n' "$3" > "$1/$2"
}

# --- fake hwmon: coretemp, k10temp (hottest), and an nvme that must be ignored
mkdir -p "$FAKE/hwmon/hwmon0" "$FAKE/hwmon/hwmon1" "$FAKE/hwmon/hwmon2"
mk "$FAKE/hwmon/hwmon0" name "coretemp"
mk "$FAKE/hwmon/hwmon0" temp1_input "45000"
mk "$FAKE/hwmon/hwmon0" temp1_label "Package id 0"
mk "$FAKE/hwmon/hwmon1" name "nvme"
mk "$FAKE/hwmon/hwmon1" temp1_input "35000"
mk "$FAKE/hwmon/hwmon2" name "k10temp"
mk "$FAKE/hwmon/hwmon2" temp1_input "60000"
mk "$FAKE/hwmon/hwmon2" temp1_label "Tctl"
mk "$FAKE/hwmon/hwmon2" temp2_input "55000"

# --- fake thermal zones: two CPU, one battery, one GPU, one "not fitted"
for z in 0 1 2 3 4; do mkdir -p "$FAKE/thermal/thermal_zone$z"; done
mk "$FAKE/thermal/thermal_zone0" type "x86_pkg_temp"
mk "$FAKE/thermal/thermal_zone0" temp "52000"
mk "$FAKE/thermal/thermal_zone1" type "BATTERY"
mk "$FAKE/thermal/thermal_zone1" temp "30000"
mk "$FAKE/thermal/thermal_zone2" type "mtktscpu"
mk "$FAKE/thermal/thermal_zone2" temp "44000"
mk "$FAKE/thermal/thermal_zone3" type "gpu-thermal"
mk "$FAKE/thermal/thermal_zone3" temp "61000"
mk "$FAKE/thermal/thermal_zone4" type "cpu"
mk "$FAKE/thermal/thermal_zone4" temp "0"

build() { # build OUT HWMON_DIR THERMAL_DIR
    # shellcheck disable=SC2086
    $CC $CFLAGS -DSYSBAR_HWMON_DIR="\"$2\"" -DSYSBAR_THERMAL_DIR="\"$3\"" \
        -o "$FAKE/$1" tools/cpu_test.c src/stats.c $LIBS
}

echo "== compile (stats.c must stay warning-free under -Werror) =="
build t_hwmon   "$FAKE/hwmon"     "$FAKE/no-thermal"
build t_thermal "$FAKE/no-hwmon"  "$FAKE/thermal"
build t_none    "$FAKE/no-hwmon"  "$FAKE/no-thermal"

fail=0
check() { # check NAME EXPECTED_SUBSTRING
    out=$("$FAKE/$1")
    printf '%-9s %s\n' "$1" "$out"
    case "$out" in
        *"$2"*) : ;;
        *) echo "  FAIL: expected '$2'"; fail=1 ;;
    esac
}

echo
echo "== results =="
check t_hwmon   "have_temp=1 temp=60.0 source=k10temp Tctl"
check t_thermal "have_temp=1 temp=52.0 source=thermal_zone0 (x86_pkg_temp)"
check t_none    "have_temp=0"

echo
if [ "$fail" -ne 0 ]; then
    echo "CPU COLLECTOR TEST FAILED"
    exit 1
fi
echo "CPU collector OK (hwmon preferred, thermal fallback filtered, 0 °C rejected)"
