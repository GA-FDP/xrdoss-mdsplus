#!/usr/bin/env bash
# libMdsIpPELICAN.so -- the MDSplus pelican:// thick-client transport.
set -euo pipefail

# Only this target: no XRootD in the host env, and no fdp:// transport or TDI
# files, which belong to mdsip-fdp. CMAKE_INSTALL_LIBDIR=lib so the plugin lands
# next to libMdsShr.so, whose RPATH ($ORIGIN/.) is how MDSplus finds it.
cmake -S "$SRC_DIR" -B build-pelican \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" \
    -DCMAKE_INSTALL_LIBDIR=lib \
    -DCMAKE_PREFIX_PATH="$PREFIX" \
    -DBUILD_TESTS=OFF \
    -DBUILD_RELAY=OFF \
    -DBUILD_OSS=OFF \
    -DBUILD_CLIENT=OFF \
    -DBUILD_PELICAN=ON

cmake --build build-pelican -j"${CPU_COUNT:-2}"
cmake --install build-pelican
