#!/usr/bin/env bash
# Builds the installable plugin inside a clean Debian or Ubuntu container.
#
#   podman run --rm -v "$PWD:/work" -w /work debian:trixie ci/build-release.sh
#
# The plugin needs libsingularity's development files, which no distro
# packages. This builds the library from source at a pinned commit, with the
# parts the plugin does not touch switched off, then builds and tests the
# plugin against it and writes a tarball to dist/.
#
# The tarball does not contain libsingularity: the shell that loads the plugin
# already has its own copy.
set -euo pipefail

LIBSINGULARITY_REPO="${LIBSINGULARITY_REPO:-https://github.com/singularityos-lab/libsingularity.git}"
# The commit singularity-desktop pinned on 2026-11-22.
LIBSINGULARITY_COMMIT="${LIBSINGULARITY_COMMIT:-ecab87838f06c6b33437a6091ca1995282542ca1}"
MESON_MIN=1.10.0
MESON_PIP=1.12.1

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${OUT:-$SRC/dist}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
PREFIX="$WORK/prefix"

. /etc/os-release
DISTRO="${ID}-${VERSION_CODENAME:-$VERSION_ID}"
ARCH="$(uname -m)"
VERSION="$(sed -n "s/^project(.*version: '\([^']*\)'.*/\1/p" "$SRC/plugin/meson.build")"

echo "==> Installing build dependencies ($DISTRO)"
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
  ca-certificates git build-essential pkg-config meson ninja-build valac \
  gettext sassc python3 python3-venv dbus-daemon \
  libgtk-4-dev libglib2.0-dev libgee-0.8-dev libjson-glib-dev libpeas-2-dev \
  libgtk4-layer-shell-dev libsoup-3.0-dev libgtksourceview-5-dev \
  libenchant-2-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
  libcups2-dev liblcms2-dev libgnutls28-dev libwayland-dev wayland-protocols \
  libfontconfig-dev libharfbuzz-dev libcairo2-dev libgdk-pixbuf-2.0-dev \
  libepoxy-dev >/dev/null

# libsingularity needs a newer Meson than Debian 13 ships.
if ! printf '%s\n%s\n' "$MESON_MIN" "$(meson --version)" | sort -V -C; then
  echo "==> Meson $(meson --version) is older than $MESON_MIN, installing $MESON_PIP"
  python3 -m venv "$WORK/meson"
  "$WORK/meson/bin/pip" install -q "meson==$MESON_PIP"
  export PATH="$WORK/meson/bin:$PATH"
fi

# valac has no binding for cups. libsingularity only calls it from C, but Meson
# still passes `--pkg cups` to valac, so give it an empty one.
if [ ! -e /usr/share/vala/vapi/cups.vapi ]; then
  mkdir -p /usr/share/vala/vapi
  printf '[CCode (cheader_filename = "cups/cups.h")]\nnamespace Cups {}\n' \
    > /usr/share/vala/vapi/cups.vapi
fi

echo "==> Building libsingularity ${LIBSINGULARITY_COMMIT:0:7}"
git init -q "$WORK/libsingularity"
git -C "$WORK/libsingularity" fetch -q --depth 1 "$LIBSINGULARITY_REPO" "$LIBSINGULARITY_COMMIT"
git -C "$WORK/libsingularity" -c advice.detachedHead=false checkout -q FETCH_HEAD
meson setup "$WORK/libsingularity/build" "$WORK/libsingularity" \
  --prefix="$PREFIX" --libdir=lib --buildtype=release \
  -Dsystem=false -Dsharing-host=false -Dintrospection=false
meson install -C "$WORK/libsingularity/build" --quiet

echo "==> Building the plugin"
export PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig"
export LD_LIBRARY_PATH="$PREFIX/lib"
meson setup "$WORK/build" "$SRC/plugin" --prefix=/usr --buildtype=release -Dplugin=enabled
meson compile -C "$WORK/build"
meson test -C "$WORK/build" --print-errorlogs
# Installing strips the build-time library path that Meson links in.
DESTDIR="$WORK/dest" meson install -C "$WORK/build" --quiet

echo "==> Packaging"
NAME="event-horizon-$VERSION-$DISTRO-$ARCH"
STAGE="$WORK/stage/event-horizon"
mkdir -p "$WORK/stage" "$OUT"
cp -r "$WORK/dest/usr/share/singularity/plugins/event-horizon" "$STAGE"
strip --strip-unneeded "$STAGE/libevent-horizon.so"
if readelf -d "$STAGE/libevent-horizon.so" | grep -E 'RPATH|RUNPATH'; then
  echo "the plugin still carries a library search path" >&2
  exit 1
fi
cp "$SRC/LICENSE" "$STAGE/"
cat > "$STAGE/BUILD-INFO" <<EOF
Event Horizon $VERSION
Built on: $PRETTY_NAME ($ARCH)
libsingularity commit: $LIBSINGULARITY_COMMIT
EOF
tar -C "$WORK/stage" -czf "$OUT/$NAME.tar.gz" event-horizon
(cd "$OUT" && sha256sum "$NAME.tar.gz" > "$NAME.tar.gz.sha256")

echo "==> $OUT/$NAME.tar.gz"
tar -tzf "$OUT/$NAME.tar.gz"
