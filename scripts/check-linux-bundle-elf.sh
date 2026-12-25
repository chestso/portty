#!/bin/bash
# check-linux-bundle-elf.sh — gate a Linux bundle binary's dynamic contract.
#
# Called at package time by make-dist-zip.sh and again by the bundle verifiers.
# A portable Linux bundle may depend at runtime only on glibc (with split
# compatibility libs on old glibc builds), libm, fontconfig and the display/GPU
# stack loaded dynamically by SDL and portty. It must not link any bundled
# library, libwayland-client (native Wayland input loads it at runtime), a
# compiler runtime, or require glibc symbols newer than the build baseline.
#
# Usage: scripts/check-linux-bundle-elf.sh BINARY
#
# The baseline is glibc 2.28 (Alma/RHEL/Rocky 8); PORTTY_BASELINE_GLIBC
# overrides it for local experiments.

set -eu

binary="${1:?usage: $0 BINARY}"
baseline="${PORTTY_BASELINE_GLIBC:-2.28}"

[ -f "$binary" ] || {
	echo "ERROR: no such bundle binary: $binary" >&2
	exit 1
}
command -v readelf >/dev/null 2>&1 || {
	echo "ERROR: readelf is required to verify the Linux bundle" >&2
	exit 1
}
command -v objdump >/dev/null 2>&1 || {
	echo "ERROR: objdump is required to verify the Linux bundle" >&2
	exit 1
}

fail=0
die() {
	echo "ERROR: $*" >&2
	fail=1
}

needed=$(readelf -d "$binary" |
	sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
# ld-linux is part of glibc and shows up when static libstdc++ uses a
# TLS/dynamic-linker symbol (e.g. __tls_get_addr); it is always present.
allowed='^(libc\.so\.6|libm\.so\.6|libfontconfig\.so\.1|libdl\.so\.2|libpthread\.so\.0|libutil\.so\.1|librt\.so\.1|ld-linux-x86-64\.so\.2|ld-linux-aarch64\.so\.1)$'
unexpected=$(printf '%s\n' "$needed" | grep -vE "$allowed" || true)
if [ -n "$unexpected" ]; then
	if printf '%s\n' "$unexpected" | grep -q '^libwayland-client'; then
		die "$binary links libwayland-client; native Wayland input must load it at runtime"
		unexpected=$(printf '%s\n' "$unexpected" | grep -v '^libwayland-client')
	fi
	if [ -n "$unexpected" ]; then
		die "$binary has unexpected dynamic dependencies:"
		printf '  %s\n' $unexpected >&2
		echo "Rebuild with --enable-release --enable-bundle against static dependencies." >&2
	fi
fi

if readelf -d "$binary" | grep -qE '\((RPATH|RUNPATH)\)'; then
	die "$binary embeds RPATH/RUNPATH"
	readelf -d "$binary" | grep -E '\((RPATH|RUNPATH)\)' >&2
fi

wl_syms=$(objdump -T "$binary" 2>/dev/null |
	awk '{ print $NF }' | grep -E '^wl_' || true)
if [ -n "$wl_syms" ]; then
	die "$binary has Wayland symbols (expected runtime dlopen, not a link):"
	printf '  %s\n' $wl_syms >&2
fi

if objdump -T "$binary" 2>/dev/null | grep -q 'GLIBC_PRIVATE'; then
	die "$binary requires GLIBC_PRIVATE symbols"
fi

versions=$(objdump -T "$binary" 2>/dev/null |
	sed -n 's/.*(\(GLIBC_[0-9][0-9.]*\)).*/\1/p' | sort -u)
if [ -n "$versions" ]; then
	newest=$(printf '%s\n' "$versions" | sed 's/^GLIBC_//' | sort -V | tail -n1)
	if [ "$(printf '%s\n%s\n' "$baseline" "$newest" | sort -V | tail -n1)" != "$baseline" ]; then
		die "$binary requires glibc $newest, newer than the $baseline baseline"
		objdump -T "$binary" 2>/dev/null |
			sed -n 's/^.*(\(GLIBC_[0-9][0-9.]*\))[[:space:]]*\(.*\)$/\1 \2/p' | while read -r ver sym; do
				num=${ver#GLIBC_}
				if [ "$(printf '%s\n%s\n' "$baseline" "$num" | sort -V | tail -n1)" != "$baseline" ]; then
					echo "  $ver $sym" >&2
				fi
			done
	fi
fi

[ "$fail" -eq 0 ] || exit 1
echo "  $(basename "$binary"): ELF baseline ok (glibc <= $baseline)"
