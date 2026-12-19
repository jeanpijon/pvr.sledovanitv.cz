#!/bin/bash
# Runs INSIDE the cross-arm64 container (see tools/build-arm64.sh).
#   /src/pvr.sledovanitv.cz  the add-on source (read-only mount)
#   /cache                   persistent: Kodi checkout + build tree
#   /out                     result: the add-on zip + unpacked directory
set -euo pipefail
XBMC_BRANCH="${XBMC_BRANCH:-Omega}"
XBMC=/cache/xbmc
BUILD=/cache/build-arm64
export HOME=/tmp

if [ ! -d "$XBMC/.git" ]; then
  git clone --depth 1 --branch "$XBMC_BRANCH" https://github.com/xbmc/xbmc.git "$XBMC"
fi

# Omega no longer ships add-on definitions; with ADDON_SRC_PREFIX only the id and the platform list matter.
mkdir -p "$BUILD/defs/pvr.sledovanitv.cz"
echo "pvr.sledovanitv.cz https://github.com/palinek/pvr.sledovanitv.cz $XBMC_BRANCH" > "$BUILD/defs/pvr.sledovanitv.cz/pvr.sledovanitv.cz.txt"
echo "all" > "$BUILD/defs/pvr.sledovanitv.cz/platforms.txt"

cd "$BUILD"
cmake -DADDONS_TO_BUILD=pvr.sledovanitv.cz \
      -DADDON_SRC_PREFIX=/src \
      -DADDONS_DEFINITION_DIR="$BUILD/defs" \
      -DCORE_SOURCE_DIR="$XBMC" \
      -DBUILD_DIR="$BUILD/work" \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX="$BUILD/install" \
      -DCMAKE_TOOLCHAIN_FILE=/opt/aarch64-linux-gnu.cmake \
      -DPACKAGE_ZIP=1 \
      "$XBMC/cmake/addons"
make -j"$(nproc)"

rm -rf /out/*
cp -a "$BUILD/install/." /out/ 2>/dev/null || true
find "$BUILD" -name 'pvr.sledovanitv.cz*.zip' -exec cp -v {} /out/ \; || true
echo "== result:"; find /out -maxdepth 4 | head -30
