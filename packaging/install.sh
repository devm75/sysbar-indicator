#!/bin/sh
#
# install.sh -- install sysbar-indicator from a GitHub release tarball.
#
# Usage (run from the extracted tarball, where bin/ share/ etc/ live):
#   ./install.sh                 # ~/.local, per-user, no root
#   sudo ./install.sh --system   # /usr/local, all users + autostart
#   ./install.sh --uninstall     # remove what this script installed
#
# Options:
#   --prefix DIR     install prefix (default: $HOME/.local)
#   --system         shorthand for --prefix /usr/local (+ system autostart)
#   --no-autostart   do not create the login autostart entry
#   --uninstall      remove the installed files
#   -h, --help       this text

set -eu

SRC=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

PREFIX="${PREFIX:-$HOME/.local}"
AUTOSTART=1
SYSTEM=0
MODE=install

while [ $# -gt 0 ]; do
    case "$1" in
        --prefix)
            [ $# -ge 2 ] || { echo "install.sh: --prefix needs a directory" >&2; exit 2; }
            PREFIX="$2"; shift 2 ;;
        --system)
            PREFIX=/usr/local; SYSTEM=1; shift ;;
        --no-autostart)
            AUTOSTART=0; shift ;;
        --uninstall)
            MODE=uninstall; shift ;;
        -h|--help)
            sed -n '3,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *)
            echo "install.sh: unknown option '$1' (try --help)" >&2; exit 2 ;;
    esac
done

APP_ID=io.github.devm75.SysbarIndicator
BIN="$PREFIX/bin/sysbar-indicator"
DESKTOP="$PREFIX/share/applications/$APP_ID.desktop"
ICON="$PREFIX/share/icons/hicolor/scalable/apps/$APP_ID.svg"
METAINFO="$PREFIX/share/metainfo/$APP_ID.metainfo.xml"

if [ "$SYSTEM" -eq 1 ]; then
    AUTOSTART_FILE=/etc/xdg/autostart/sysbar-indicator.desktop
else
    AUTOSTART_FILE="${XDG_CONFIG_HOME:-$HOME/.config}/autostart/sysbar-indicator.desktop"
fi

if [ "$MODE" = uninstall ]; then
    rm -f "$BIN" "$DESKTOP" "$ICON" "$METAINFO" "$AUTOSTART_FILE"
    echo "removed sysbar-indicator from $PREFIX and $AUTOSTART_FILE"
    exit 0
fi

# Locate the payload: either this directory, or the single top-level directory
# that CPack puts inside the release tarball.
PAYLOAD="$SRC"
if [ ! -d "$PAYLOAD/bin" ]; then
    for candidate in "$SRC"/*/; do
        if [ -d "$candidate/bin" ]; then
            PAYLOAD="${candidate%/}"
            break
        fi
    done
fi

[ -x "$PAYLOAD/bin/sysbar-indicator" ] || {
    echo "install.sh: cannot find bin/sysbar-indicator next to me or one level down" >&2
    echo "            run me from the extracted release tarball (or from a 'cmake --install' prefix)" >&2
    exit 1
}

mkdir -p "$PREFIX/bin" \
         "$PREFIX/share/applications" \
         "$PREFIX/share/icons/hicolor/scalable/apps" \
         "$PREFIX/share/metainfo"

install -m 755 "$PAYLOAD/bin/sysbar-indicator" "$BIN"
[ -f "$PAYLOAD/share/applications/$APP_ID.desktop" ] && \
    install -m 644 "$PAYLOAD/share/applications/$APP_ID.desktop" "$DESKTOP"
[ -f "$PAYLOAD/share/icons/hicolor/scalable/apps/$APP_ID.svg" ] && \
    install -m 644 "$PAYLOAD/share/icons/hicolor/scalable/apps/$APP_ID.svg" "$ICON"
[ -f "$PAYLOAD/share/metainfo/$APP_ID.metainfo.xml" ] && \
    install -m 644 "$PAYLOAD/share/metainfo/$APP_ID.metainfo.xml" "$METAINFO"

if [ "$AUTOSTART" -eq 1 ]; then
    for candidate in \
        "$PAYLOAD/etc/xdg/autostart/sysbar-indicator.desktop" \
        "$PAYLOAD/share/sysbar-indicator/sysbar-indicator.desktop" \
        "$SRC/sysbar-indicator.desktop"
    do
        if [ -f "$candidate" ]; then
            mkdir -p "$(dirname "$AUTOSTART_FILE")"
            install -m 644 "$candidate" "$AUTOSTART_FILE"
            break
        fi
    done
fi

# Refresh the desktop/icon caches when the tools are available.
command -v update-desktop-database >/dev/null 2>&1 && \
    update-desktop-database "$PREFIX/share/applications" 2>/dev/null || true
command -v gtk-update-icon-cache >/dev/null 2>&1 && \
    gtk-update-icon-cache -f -t "$PREFIX/share/icons/hicolor" 2>/dev/null || true

cat <<EOF
installed:
  $BIN
  $DESKTOP
  $ICON
  $METAINFO
$([ "$AUTOSTART" -eq 1 ] && echo "  $AUTOSTART_FILE")

start it now:      $BIN &
check the values:  $BIN --once
quit it:           right-click the indicator -> Quit  (or: pkill -f -x '$BIN')

The label only appears if the GNOME AppIndicator extension is enabled:
  gnome-extensions enable appindicatorsupport@rgcjonas.gmail.com
Uninstall with:    $0 --uninstall --prefix $PREFIX
EOF
