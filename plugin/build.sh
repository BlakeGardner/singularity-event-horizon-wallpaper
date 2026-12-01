#!/usr/bin/env bash
# Build the plugin in the Singularity build container, against the Singularity
# installed under /opt/local on this machine.
#   ./build.sh            compile into plugin/build
#   ./build.sh test       compile, then run the parser tests
#   ./build.sh install    compile, then copy into ~/.local/share/singularity/plugins/event-horizon
# Installing does not enable the plugin, and a running shell keeps the old
# module until it restarts (kill -USR1 the singularity-desktop process).
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(dirname "$HERE")"
IMAGE="${IMAGE:-localhost/singularity-build:sid}"
PREFIX="${SINGULARITY_PREFIX:-/opt/local}"

podman run --rm --userns=keep-id --security-opt label=disable \
    -e HOME=/tmp -e PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig" \
    -v "$REPO:/work" -v "$PREFIX:$PREFIX:ro" -w /work/plugin \
    "$IMAGE" sh -c '
        [ -d build ] || meson setup build --buildtype=release >/dev/null
        ninja -C build
        if [ "$1" = test ]; then meson test -C build --print-errorlogs; fi' sh "${1:-}"

if [ "${1:-}" = install ]; then
    DEST="${XDG_DATA_HOME:-$HOME/.local/share}/singularity/plugins/event-horizon"
    mkdir -p "$DEST"
    # Replace the module by rename, never in place: a running shell may have it mapped.
    cp "$HERE/build/libevent-horizon.so" "$DEST/.libevent-horizon.so.new"
    mv -f "$DEST/.libevent-horizon.so.new" "$DEST/libevent-horizon.so"
    cp "$HERE/event-horizon.plugin" "$DEST/"
    rm -rf "$DEST/pack"
    cp -r "$REPO/pack" "$DEST/pack"
    echo "installed to $DEST"
fi
