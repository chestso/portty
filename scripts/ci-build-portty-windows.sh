#!/bin/bash
# Configure, build and pre-build the Windows tests against the bundle prefix.
set -eu
prefix="$(cygpath -u "$BUNDLE_PREFIX_WIN")"
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig:$prefix/lib64/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
./autogen.sh
mkdir -p build
cd build
sh ../configure --enable-release --enable-bundle
make -j"$(nproc)"
make -j"$(nproc)" -C tests check-programs
make verify-conpty
make dist-portable
