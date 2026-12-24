#!/bin/bash
# Verify the ConPTY bundle and package the Windows bundle.
set -eu
prefix="$(cygpath -u "$BUNDLE_PREFIX_WIN")"
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
make -C build verify-conpty
make -C build dist-portable
