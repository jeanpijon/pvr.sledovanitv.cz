#!/bin/bash
# Cross-compile the add-on for LibreELEC on a Raspberry Pi 4 (aarch64) inside Docker.
# Result: build/arm64/ (add-on directory, pvr.sledovanitv.cz.so.<ver>, zip).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/.." && pwd)"
CACHE="${SLEDOVANITV_BUILD_CACHE:-$HOME/.cache/sledovanitv-build}"
mkdir -p "$CACHE" "$REPO/build/arm64"

docker build -q --target cross-arm64 -t sledovanitv-cross-arm64 "$HERE/docker"
# The add-on must live in a directory named like its id (the Kodi superbuild appends the id to ADDON_SRC_PREFIX).
docker run --rm --user "$(id -u):$(id -g)" \
  -v "$REPO":/src/pvr.sledovanitv.cz:ro \
  -v "$CACHE":/cache \
  -v "$REPO/build/arm64":/out \
  -v "$HERE/docker/build-in-container.sh":/build.sh:ro \
  sledovanitv-cross-arm64 bash /build.sh
