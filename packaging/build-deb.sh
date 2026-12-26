#!/bin/sh
# Build a .deb of Ultimate Shell, stamped for the distro you run this on.
#   sh packaging/build-deb.sh             -> xfce4-ultimate-shell_0.5.0-1~noble_amd64.deb
#   sh packaging/build-deb.sh forky       -> xfce4-ultimate-shell_0.5.0-1~forky_amd64.deb
# Needs the build dependencies from docs/BUILDING.md plus:  sudo apt install dpkg-dev
#
# Build it on the distro it is meant for. The panel ABI (4.18 vs 4.20) and the
# libx11 / libxtst / libwnck sonames differ, so a .deb built on 24.04 must not be
# installed on 26.04 - that is what the ~suite in the version is for.
set -e

SRC=$(cd "$(dirname "$0")/.." && pwd)
VER=$(sed -n "s/^ *version: *'\([^']*\)'.*/\1/p" "$SRC/meson.build" | head -n1)
ARCH=$(dpkg --print-architecture)
PKG=xfce4-ultimate-shell

if [ -n "$1" ]; then
    SUITE=$1
else
    SUITE=$(. /etc/os-release 2>/dev/null && echo "${VERSION_CODENAME:-${ID}${VERSION_ID}}")
fi
[ -n "$SUITE" ] || SUITE=local
FULLVER="${VER}-1~${SUITE}"
OUT="$SRC/${PKG}_${FULLVER}_${ARCH}.deb"

for tool in meson ninja msgfmt dpkg-deb dpkg-shlibdeps strip; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "Missing '$tool'. Install it first:  sudo apt install meson ninja-build gettext dpkg-dev binutils"; exit 1; }
done

# Build outside the source folder (VirtualBox shared folders cause clock-skew errors)
WORK=$(mktemp -d "${TMPDIR:-/tmp}/${PKG}-deb.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
BUILD="$WORK/build"
STAGE="$WORK/stage"

echo "==> Building $PKG $FULLVER ($ARCH, suite $SUITE)"
meson setup "$BUILD" "$SRC" --prefix=/usr --buildtype=release >/dev/null
ninja -C "$BUILD"
DESTDIR="$STAGE" meson install -C "$BUILD" --no-rebuild >/dev/null

# Strip debug symbols (smaller package)
find "$STAGE" -name '*.so' -exec strip --strip-unneeded {} \;

# Docs + copyright
DOC="$STAGE/usr/share/doc/$PKG"
install -d "$DOC"
install -m644 "$SRC/README.md"    "$DOC/README.md"
install -m644 "$SRC/CHANGELOG.md" "$DOC/CHANGELOG.md"
install -d "$DOC/docs"
install -m644 "$SRC"/docs/*.md "$DOC/docs/"
{
    echo "Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/"
    echo "Upstream-Name: $PKG"
    echo "Upstream-Contact: eixert23 <https://github.com/eixert23/xfce4-ultimate-shell>"
    echo
    echo "Files: *"
    echo "Copyright: 2026 eixert23 and the Ultimate Shell contributors"
    echo "License: GPL-2+"
    echo " On Debian systems the full text is in /usr/share/common-licenses/GPL-2."
    echo
    echo "Files: po/*"
    echo "Copyright: 2026 Nestor Diaz <nestor@freepress.coop> (n3storm) and the translators"
    echo "License: GPL-2+"
    echo " Initial gettext support and catalogues contributed via pull request #2."
    echo " On Debian systems the full text is in /usr/share/common-licenses/GPL-2."
} > "$DOC/copyright"

# Library dependencies, worked out from the built files
mkdir -p "$WORK/debian"
printf 'Source: %s\n\nPackage: %s\nArchitecture: any\n' "$PKG" "$PKG" > "$WORK/debian/control"
SHLIBS=$(cd "$WORK" && dpkg-shlibdeps -O $(find "$STAGE" -name '*.so') 2>/dev/null \
         | sed -n 's/^shlibs:Depends=//p')
DEPENDS="xfce4-panel${SHLIBS:+, $SHLIBS}"

SIZE=$(du -sk "$STAGE/usr" | cut -f1)
install -d "$STAGE/DEBIAN"
cat > "$STAGE/DEBIAN/control" <<CTRL
Package: $PKG
Version: $FULLVER
Architecture: $ARCH
Maintainer: Ultimate Shell <noreply@localhost>
Installed-Size: $SIZE
Section: xfce
Priority: optional
Depends: $DEPENDS
Recommends: appmenu-gtk3-module, pavucontrol, bluez, network-manager, gnome-themes-extra
Suggests: xfce4-taskmanager, upower, power-profiles-daemon
Description: macOS- and Windows-style desktop shell for the Xfce panel
 Ultimate Shell turns the Xfce panel into a complete desktop shell: a macOS
 layout (top bar, global menu, dock, Launchpad) or a Windows layout (Start
 menu, taskbar with live thumbnails), with its own system tray (sound,
 Bluetooth, drives, power), clock and calendar, notifications and workspaces.
CTRL

cat > "$STAGE/DEBIAN/postinst" <<'PI'
#!/bin/sh
set -e
if [ "$1" = configure ]; then
    echo "Ultimate Shell installed. Restart the panel (xfce4-panel -r), then add it via"
    echo "Panel > Add New Items > Ultimate Shell."
fi
exit 0
PI
chmod 755 "$STAGE/DEBIAN/postinst"

dpkg-deb --build --root-owner-group "$STAGE" "$OUT" >/dev/null
echo "==> Done: $OUT"
echo "    Install with:  sudo apt install \"$OUT\""
