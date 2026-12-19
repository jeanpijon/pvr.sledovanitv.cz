# Build environments for the add-on. Only Docker is needed on the workstation.
#   docker build --target test        -> x86 image with g++ + jsoncpp, runs the unit tests
#   docker build --target cross-arm64 -> x86 image with an aarch64-linux-gnu toolchain
# Debian 12 (bookworm): glibc 2.36 / GCC 12, i.e. not newer than LibreELEC 12 (glibc 2.38, libstdc++ 6.0.32),
# so the binaries built here load on the box.
FROM debian:bookworm-slim AS base
RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      ca-certificates curl git cmake make zip unzip patch python3 \
 && rm -rf /var/lib/apt/lists/*

FROM base AS test
RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends g++ libjsoncpp-dev \
 && rm -rf /var/lib/apt/lists/*

FROM base AS cross-arm64
RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      gcc-aarch64-linux-gnu g++-aarch64-linux-gnu binutils-aarch64-linux-gnu \
 && rm -rf /var/lib/apt/lists/*
COPY aarch64-linux-gnu.cmake /opt/aarch64-linux-gnu.cmake
