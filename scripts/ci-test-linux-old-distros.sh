#!/bin/bash
# Run the old-distro Linux bundle smokes in disposable containers.
#
# Verifies a packaged bundle on the runtime floors it promises to support:
#   - AlmaLinux 8 (glibc 2.28): load/version, headless smoke, X11 smoke with
#     no libwayland-client loaded;
#   - Ubuntu 20.04 (glibc 2.31, libwayland-client 1.18): the same plus a
#     headless-wayland compositor smoke under weston's X11 backend, including
#     a real pointer click through portty's native wl_pointer.
#
# Used by release verification and useful locally; the Linux build job runs
# scripts/ci-test-linux-baseline.sh directly inside its Alma 8 container.
#
# Usage: scripts/ci-test-linux-old-distros.sh ARCHIVE [EXPECTED_VERSION]
#
# Environment:
#   PORTTY_CONTAINER_ENGINE  docker or podman (auto-detected)
#   PORTTY_ALMA_IMAGE        default: pinned AlmaLinux 8 digest
#   PORTTY_UBUNTU_IMAGE      default: pinned Ubuntu 20.04 digest
set -eu

script_dir="$(cd "$(dirname "$0")" && pwd)"
archive="${1:?usage: $0 ARCHIVE [EXPECTED_VERSION]}"
expected="${2:-}"
[ -f "$archive" ] || {
	echo "ERROR: no such bundle archive: $archive" >&2
	exit 1
}
archive="$(cd "$(dirname "$archive")" && pwd)/$(basename "$archive")"

if [ -n "${PORTTY_CONTAINER_ENGINE:-}" ]; then
	engine="$PORTTY_CONTAINER_ENGINE"
elif command -v docker >/dev/null 2>&1; then
	engine=docker
elif command -v podman >/dev/null 2>&1; then
	engine=podman
else
	echo "ERROR: docker or podman is required to test old distros" >&2
	exit 1
fi

alma_image="${PORTTY_ALMA_IMAGE:-docker.io/library/almalinux@sha256:768bedc30fe0a536adb0a65d2eddb7caad364e514fbddd0ae9e026975f590342}"
ubuntu_image="${PORTTY_UBUNTU_IMAGE:-docker.io/library/ubuntu@sha256:8feb4d8ca5354def3d8fce243717141ce31e2c428701f6682bd2fafe15388214}"
bundle_in_container="/bundle/$(basename "$archive")"

engine_flags=()
if [ "$engine" = podman ] && [ -d /sys/fs/selinux ]; then
	engine_flags+=(--security-opt label=disable)
fi

run_baseline() {
	image="$1"
	shift
	"$engine" run --rm ${engine_flags[@]+"${engine_flags[@]}"} \
		-v "$script_dir:/scripts:ro" \
		-v "$archive:$bundle_in_container:ro" \
		"$image" bash -c "$1
bash /scripts/ci-test-linux-baseline.sh '$bundle_in_container' '$expected'"
}

echo "==> Old-distro smoke: AlmaLinux 8 (glibc 2.28)"
run_baseline "$alma_image" '
set -eu
dnf -y -q install --setopt=install_weak_deps=False \
	fontconfig mesa-vulkan-drivers vulkan-loader \
	xorg-x11-server-Xvfb xorg-x11-xkb-utils xkeyboard-config ncurses \
	dejavu-sans-mono-fonts >/dev/null
'

echo "==> Old-distro smoke: Ubuntu 20.04 (Wayland 1.18)"
run_baseline "$ubuntu_image" '
set -eu
export DEBIAN_FRONTEND=noninteractive
apt-get -qq update >/dev/null
apt-get -qq install -y --no-install-recommends \
	weston xvfb mesa-vulkan-drivers libvulkan1 \
	libfontconfig1 libwayland-client0 libwayland-cursor0 libwayland-egl1 \
	libxkbcommon0 libxkbcommon-x11-0 \
	libx11-6 libxext6 libxrandr2 libxrender1 libxfixes3 libxcursor1 libxi6 \
	fonts-dejavu-core xdotool ncurses-bin file >/dev/null
'

echo "==> Old-distro smokes passed"
