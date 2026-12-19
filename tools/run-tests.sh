#!/bin/bash
# Build and run the unit tests (tests/) in an x86 Docker container.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/.." && pwd)"
docker build -q --target test -t sledovanitv-test "$HERE/docker"
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp \
  -v "$REPO":/src:ro -v /tmp/sledovanitv-test-build:/build \
  sledovanitv-test bash -c 'cmake -S /src/tests -B /build -DCMAKE_BUILD_TYPE=Debug >/dev/null && cmake --build /build -j"$(nproc)" && /build/sledovanitv_tests'
