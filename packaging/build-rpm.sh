#!/bin/sh
# Build an .rpm of Ultimate Shell for the Fedora release you run this on.
#   sh packaging/build-rpm.sh     -> xfce4-ultimate-shell-0.8.0-1.fc45.x86_64.rpm
# Needs the build dependencies from docs/BUILDING.md plus:  sudo dnf install rpm-build
#
# Build it on the release it is meant for: the panel and library versions differ
# between them, and that is what the .fcNN in the name is for.
# Extra arguments go to rpmbuild.
set -e

SRC=$(cd "$(dirname "$0")/.." && pwd)
VER=$(sed -n "s/^ *version: *'\([^']*\)'.*/\1/p" "$SRC/meson.build" | head -n1)
PKG=xfce4-ultimate-shell

for tool in rpmbuild meson ninja msgfmt tar; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "Missing '$tool'. Install it first:  sudo dnf install rpm-build meson ninja-build gettext tar"; exit 1; }
done

# Build outside the source folder (shared folders cause clock-skew errors)
WORK=$(mktemp -d "${TMPDIR:-/tmp}/${PKG}-rpm.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/SOURCES" "$WORK/$PKG-$VER"

# Only what the build needs, so stray build folders and experiments stay out
(cd "$SRC" && tar cf - meson.build ultimateshell.desktop xfce4-ultimate-shell-settings.desktop README.md CHANGELOG.md LICENSE \
    src gtkmodule icons po docs/*.md) | tar xf - -C "$WORK/$PKG-$VER"
tar czf "$WORK/SOURCES/$PKG-$VER.tar.gz" -C "$WORK" "$PKG-$VER"

echo "==> Building $PKG $VER"
rpmbuild -bb "$@" --define "_topdir $WORK" --define "ver $VER" "$SRC/packaging/$PKG.spec"

for f in "$WORK"/RPMS/*/*.rpm; do
    cp "$f" "$SRC/"
    echo "==> Done: $SRC/$(basename "$f")"
    echo "    Install with:  sudo dnf install \"$SRC/$(basename "$f")\""
done
