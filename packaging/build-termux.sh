#!/data/data/com.termux/files/usr/bin/sh
# Build a .deb of Ultimate Shell for Termux (Android). Run it inside Termux:
#   sh packaging/build-termux.sh        -> xfce4-ultimate-shell_0.8.0_termux_aarch64.deb
# It installs what the build needs first. See docs/TERMUX.md.
#
# From the Termux port by novaphantom000 (github.com/novaphantom000/Panelxfce4ultimate).
set -e
umask 022                     # Termux makes files private; a package needs them readable

case "$PREFIX" in
    */com.termux/*) ;;
    *) echo "Run this inside Termux."; exit 1 ;;
esac

SRC=$(cd "$(dirname "$0")/.." && pwd)
VER=$(sed -n "s/^ *version: *'\([^']*\)'.*/\1/p" "$SRC/meson.build" | head -n1)
ARCH=$(dpkg --print-architecture)
PKG=xfce4-ultimate-shell
OUT_DIR=${OUT_DIR:-$SRC}
OUT="$OUT_DIR/${PKG}_${VER}_termux_${ARCH}.deb"

DEPENDS="glib gtk3 gtk-update-icon-cache libcairo pango gdk-pixbuf atk xfce4-panel libxfce4ui libxfce4util xfconf
libwnck libx11 libxtst libxcomposite libxdamage libdbusmenu libdbusmenu-gtk3 procps"

echo "==> Installing what the build needs"
export DEBIAN_FRONTEND=noninteractive
pkg update -y
pkg install -y x11-repo
pkg update -y                 # so that the packages of x11-repo are seen
# shellcheck disable=SC2086
pkg install -y clang ninja pkg-config binutils gettext python python-pip $DEPENDS
command -v meson >/dev/null 2>&1 || pip install meson || pip install --break-system-packages meson

WORK=$(mktemp -d "${TMPDIR:-$PREFIX/tmp}/$PKG.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
STAGE="$WORK/stage"

echo "==> Building $PKG $VER ($ARCH)"
meson setup "$WORK/build" "$SRC" --prefix="$PREFIX" --libdir=lib --buildtype=release
ninja -C "$WORK/build"
DESTDIR="$STAGE" meson install -C "$WORK/build" --no-rebuild >/dev/null

SO="$STAGE$PREFIX/lib/xfce4/panel/plugins/libultimateshell.so"
[ -f "$SO" ] || { echo "The plugin is not where the panel looks for it: $SO"; exit 1; }
find "$STAGE" -name '*.so' -exec strip --strip-unneeded {} \;
rm -rf "$STAGE$PREFIX/share/locale"            # Termux has no translations

DOC="$STAGE$PREFIX/share/doc/$PKG"
mkdir -p "$DOC" "$STAGE/DEBIAN"
cp "$SRC/README.md" "$SRC/CHANGELOG.md" "$SRC/LICENSE" "$SRC/docs/TERMUX.md" "$DOC/"

cat > "$STAGE/DEBIAN/control" <<CTL
Package: $PKG
Version: $VER
Architecture: $ARCH
Maintainer: eixert23 <noreply@localhost>
Installed-Size: $(du -sk "$STAGE$PREFIX" | cut -f1)
Depends: $(echo $DEPENDS | sed 's/ /, /g')
Recommends: vala-panel-appmenu, pulseaudio, pavucontrol
Homepage: https://github.com/eixert23/xfce4-ultimate-shell
Description: macOS- and Windows-style desktop shell for the Xfce panel (experimental on Termux)
CTL

dpkg-deb --build --root-owner-group "$STAGE" "$OUT" >/dev/null
echo "==> Done: $OUT"
echo "    Install with:  pkg install \"$OUT\""
echo "    Then, inside the desktop:  xfce4-panel -r"
