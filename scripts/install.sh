#!/bin/sh
# install.sh — install the latest portty release bundle for the current user.
#
# Usage:
#   curl -fsSL https://chest.so/portty/install.sh | sh
#   sh install.sh [--version vX.Y.Z] [--prefix DIR] [--app-dir DIR]
#                 [--no-desktop] [--uninstall]
#
# Linux installs the relocatable bundle under $HOME/.local/opt/portty, links
# $HOME/.local/bin/portty, and copies the desktop entry and icons into
# $XDG_DATA_HOME. macOS installs Portty.app into /Applications (or
# ~/Applications) and writes a portty launcher into $HOME/.local/bin.
#
# Environment overrides:
#   PORTTY_VERSION        release tag to install (default: latest release)
#   PORTTY_PREFIX         Linux install directory
#   PORTTY_APP_DIR        macOS application directory
#   PORTTY_BIN_DIR        directory for the portty launcher (default: ~/.local/bin)
#   PORTTY_NO_DESKTOP=1   skip the Linux desktop entry and icons
#   PORTTY_UNINSTALL=1    remove the installed files
#   PORTTY_DOWNLOAD_BASE  base URL holding the release assets and SHA256SUMS

set -eu

say() { printf '==> %s\n' "$*"; }
warn() { printf 'portty-install: warning: %s\n' "$*" >&2; }
die() {
	printf 'portty-install: error: %s\n' "$*" >&2
	exit 1
}

have() { command -v "$1" >/dev/null 2>&1; }

http_get() {
	# http_get URL OUTFILE
	if have curl; then
		curl -fsSL --retry 3 -o "$2" "$1"
	elif have wget; then
		wget -q -O "$2" "$1"
	else
		die "curl or wget is required"
	fi
}

latest_tag() {
	if have curl; then
		effective=$(curl -fsSLI -o /dev/null -w '%{url_effective}' \
			https://github.com/chestso/portty/releases/latest) ||
			die "could not resolve the latest release"
		tag=${effective##*/}
	elif have wget; then
		tag=$(wget -q -O - \
			https://api.github.com/repos/chestso/portty/releases/latest |
			sed -n 's/.*"tag_name": *"\([^"]*\)".*/\1/p' | head -1)
	else
		die "curl or wget is required"
	fi
	case "$tag" in
	v[0-9]*) ;;
	*) die "could not determine the latest release tag (got '$tag')" ;;
	esac
	printf '%s' "$tag"
}

sha256_of() {
	if have sha256sum; then
		sha256sum "$1" | awk '{ print $1 }'
	elif have shasum; then
		shasum -a 256 "$1" | awk '{ print $1 }'
	elif have openssl; then
		openssl dgst -sha256 "$1" | awk '{ print $NF }'
	else
		return 1
	fi
}

usage() {
	cat <<'EOF'
Install the latest portty release bundle for the current user.

Usage:
  curl -fsSL https://chest.so/portty/install.sh | sh
  sh install.sh [options]

Options:
  --version TAG      release tag to install (default: latest release)
  --prefix DIR       Linux install directory (default: ~/.local/opt/portty)
  --app-dir DIR      macOS application directory (default: /Applications,
                     or ~/Applications when /Applications is not writable)
  --no-desktop       skip the Linux desktop entry and icons
  --uninstall        remove the installed files
  -h, --help         show this help

Pass options through a pipe as: curl -fsSL ... | sh -s -- --version v0.31.0
Environment: PORTTY_VERSION, PORTTY_PREFIX, PORTTY_APP_DIR, PORTTY_BIN_DIR,
PORTTY_NO_DESKTOP, PORTTY_UNINSTALL, PORTTY_DOWNLOAD_BASE.
EOF
}

version=${PORTTY_VERSION:-}
prefix=${PORTTY_PREFIX:-}
app_dir=${PORTTY_APP_DIR:-}
bin_dir=${PORTTY_BIN_DIR:-$HOME/.local/bin}
no_desktop=0
uninstall=0
case "${PORTTY_NO_DESKTOP:-0}" in 1 | true | yes) no_desktop=1 ;; esac
case "${PORTTY_UNINSTALL:-0}" in 1 | true | yes) uninstall=1 ;; esac

while [ $# -gt 0 ]; do
	case "$1" in
	--version)
		[ $# -ge 2 ] || die "--version needs a value"
		version=$2
		shift 2
		;;
	--version=*)
		version=${1#*=}
		shift
		;;
	--prefix)
		[ $# -ge 2 ] || die "--prefix needs a value"
		prefix=$2
		shift 2
		;;
	--prefix=*)
		prefix=${1#*=}
		shift
		;;
	--app-dir)
		[ $# -ge 2 ] || die "--app-dir needs a value"
		app_dir=$2
		shift 2
		;;
	--app-dir=*)
		app_dir=${1#*=}
		shift
		;;
	--no-desktop)
		no_desktop=1
		shift
		;;
	--uninstall)
		uninstall=1
		shift
		;;
	-h | --help)
		usage
		exit 0
		;;
	*)
		die "unknown option: $1 (try --help)"
		;;
	esac
done

os=$(uname -s)
arch_raw=$(uname -m)
case "$os" in
Linux)
	platform=linux
	case "$arch_raw" in
	x86_64 | amd64) arch=x86_64 ;;
	aarch64 | arm64) arch=aarch64 ;;
	*) die "no Linux bundle for architecture $arch_raw" ;;
	esac
	;;
Darwin)
	platform=macos
	case "$arch_raw" in
	arm64 | aarch64) arch=arm64 ;;
	x86_64 | amd64) arch=x86_64 ;;
	*) die "no macOS bundle for architecture $arch_raw" ;;
	esac
	;;
*)
	die "unsupported operating system: $os (Windows users run install.ps1 in PowerShell)"
	;;
esac

if [ "$platform" = macos ]; then
	if [ -z "$app_dir" ]; then
		if [ -d /Applications/Portty.app ]; then
			app_dir=/Applications
		elif [ -d "$HOME/Applications/Portty.app" ]; then
			app_dir=$HOME/Applications
		elif [ -w /Applications ]; then
			app_dir=/Applications
		else
			app_dir=$HOME/Applications
		fi
	fi
else
	[ -n "$prefix" ] || prefix=$HOME/.local/opt/portty
fi

if [ "$uninstall" -eq 1 ]; then
	if [ "$platform" = linux ]; then
		rm -rf "$prefix"
		rm -f "$bin_dir/portty" 2>/dev/null || true
		data_home=${XDG_DATA_HOME:-$HOME/.local/share}
		rm -f "$data_home/applications/portty.desktop"
		rm -f "$data_home/icons/hicolor/scalable/apps/portty.svg"
		rm -f "$data_home/icons/hicolor/symbolic/apps/portty-symbolic.svg"
		say "Removed $prefix"
		say "Your configuration in ${XDG_CONFIG_HOME:-$HOME/.config}/portty is untouched"
	else
		rm -rf "$app_dir/Portty.app"
		rm -f "$bin_dir/portty" 2>/dev/null || true
		say "Removed $app_dir/Portty.app"
		say "Your configuration in $HOME/Library/Application Support/portty is untouched"
	fi
	exit 0
fi

if [ -n "$version" ]; then
	case "$version" in
	v*) tag=$version ;;
	*) tag=v$version ;;
	esac
else
	tag=$(latest_tag)
fi
ver=${tag#v}
asset="portty-$ver-$platform-$arch-sdl3"
if [ "$platform" = linux ]; then
	asset="$asset.tar.gz"
else
	asset="$asset.zip"
fi
base=${PORTTY_DOWNLOAD_BASE:-https://github.com/chestso/portty/releases/download/$tag}
base=${base%/}

tmp=$(mktemp -d "${TMPDIR:-/tmp}/portty-install.XXXXXX")
trap 'rm -rf "$tmp"' 0
trap 'exit 1' 1 2 3 15

say "Portty $tag ($platform-$arch)"
say "Downloading $base/$asset"
http_get "$base/$asset" "$tmp/$asset" ||
	die "failed to download $asset from $base (no $platform-$arch bundle in $tag?)"
[ -s "$tmp/$asset" ] || die "empty download: $asset"

if http_get "$base/SHA256SUMS" "$tmp/SHA256SUMS" 2>/dev/null; then
	want=$(awk -v f="$asset" '$2 == f || $2 == ("*" f) { print $1; exit }' "$tmp/SHA256SUMS")
	[ -n "$want" ] || die "SHA256SUMS has no entry for $asset"
	if got=$(sha256_of "$tmp/$asset"); then
		[ "$got" = "$want" ] || die "checksum mismatch for $asset"
		say "Checksum verified"
	else
		warn "no sha256 tool found; skipping checksum verification"
	fi
else
	warn "no SHA256SUMS in $tag; skipping checksum verification"
fi

if [ "$platform" = linux ]; then
	case "$prefix" in
	/*) ;;
	*) die "install prefix must be an absolute path: $prefix" ;;
	esac
	case "$prefix" in
	/ | /usr | /usr/local | "$HOME") die "refusing to install into $prefix" ;;
	esac

	say "Extracting $asset"
	mkdir -p "$tmp/stage"
	tar -xzf "$tmp/$asset" -C "$tmp/stage"
	src=$(find "$tmp/stage" -mindepth 1 -maxdepth 1 -type d | head -1)
	[ -n "$src" ] || die "unexpected archive layout in $asset"
	mkdir -p "$(dirname "$prefix")" || die "cannot create $(dirname "$prefix")"
	if ! rm -rf "$prefix" 2>/dev/null; then
		die "cannot replace $prefix (check permissions or use --prefix)"
	fi
	mv "$src" "$prefix"
	say "Installed to $prefix"

	mkdir -p "$bin_dir"
	ln -sf "$prefix/bin/portty" "$bin_dir/portty"
	say "Linked $bin_dir/portty -> $prefix/bin/portty"

	if [ "$no_desktop" -eq 0 ]; then
		data_home=${XDG_DATA_HOME:-$HOME/.local/share}
		apps_dir=$data_home/applications
		icons_dir=$data_home/icons/hicolor
		mkdir -p "$apps_dir" "$icons_dir/scalable/apps" "$icons_dir/symbolic/apps"
		awk -v exe="$prefix/bin/portty" '
			/^Exec=/ { print "Exec=\"" exe "\""; next }
			{ print }
		' "$prefix/share/applications/portty.desktop" >"$apps_dir/portty.desktop"
		cp "$prefix/share/icons/hicolor/scalable/apps/portty.svg" \
			"$icons_dir/scalable/apps/portty.svg"
		if [ -f "$prefix/share/icons/hicolor/symbolic/apps/portty-symbolic.svg" ]; then
			cp "$prefix/share/icons/hicolor/symbolic/apps/portty-symbolic.svg" \
				"$icons_dir/symbolic/apps/portty-symbolic.svg"
		fi
		if have update-desktop-database; then
			update-desktop-database "$apps_dir" >/dev/null 2>&1 || true
		fi
		if have gtk-update-icon-cache; then
			gtk-update-icon-cache -q -t "$icons_dir" >/dev/null 2>&1 || true
		fi
		say "Installed desktop entry and icons"
	fi

	case ":${PATH:-}:" in
	*":$bin_dir:"*) ;;
	*) say "Add $bin_dir to PATH: export PATH=\"$bin_dir:\$PATH\"" ;;
	esac
	say "Run: portty"
else
	say "Extracting $asset"
	mkdir -p "$tmp/stage"
	if have ditto; then
		ditto -xk "$tmp/$asset" "$tmp/stage"
	elif have unzip; then
		unzip -q "$tmp/$asset" -d "$tmp/stage"
	else
		die "unzip or ditto is required"
	fi
	app=$(find "$tmp/stage" -mindepth 1 -maxdepth 3 -name Portty.app -type d | head -1)
	[ -n "$app" ] || die "no Portty.app in $asset"
	mkdir -p "$app_dir" || die "cannot create $app_dir"
	if ! rm -rf "$app_dir/Portty.app" 2>/dev/null; then
		die "cannot replace $app_dir/Portty.app (check permissions or use --app-dir)"
	fi
	mv "$app" "$app_dir/Portty.app"
	say "Installed $app_dir/Portty.app"

	# The app's wrapper resolves its resources relative to its own path, so a
	# symlink in ~/.local/bin would break it; write a small launcher instead.
	mkdir -p "$bin_dir"
	cat >"$bin_dir/portty" <<EOF
#!/bin/sh
exec "$app_dir/Portty.app/Contents/MacOS/portty" "\$@"
EOF
	chmod 755 "$bin_dir/portty"
	say "Launcher: $bin_dir/portty"

	case ":${PATH:-}:" in
	*":$bin_dir:"*) ;;
	*) say "Add $bin_dir to PATH: export PATH=\"$bin_dir:\$PATH\"" ;;
	esac
	say "Run: open -a Portty   (or: portty, when $bin_dir is on PATH)"
fi
