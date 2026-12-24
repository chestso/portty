#!/bin/bash
# Test scripts/install.sh against the bundle built in this job, using a
# file:// download base so the test needs no network. Installs into a temp
# directory, checks the installed files and binary, uninstalls, and checks
# that a tampered checksum is rejected.
set -eu

archive="${1:?usage: $0 BUNDLE_ARCHIVE}"
name="$(basename "$archive")"
case "$name" in
portty-*-linux-*-sdl3.tar.gz) platform=linux ;;
portty-*-macos-*-sdl3.zip) platform=macos ;;
*)
	echo "ERROR: unexpected bundle name: $name" >&2
	exit 1
	;;
esac
version="${name#portty-}"
version="${version%-"$platform"-*}"
[ -n "$version" ] && [ "$version" != "$name" ] || {
	echo "ERROR: could not parse the version from $name" >&2
	exit 1
}

if command -v sha256sum >/dev/null 2>&1; then
	sha256() { sha256sum "$1" | awk '{ print $1 }'; }
else
	sha256() { shasum -a 256 "$1" | awk '{ print $1 }'; }
fi

dir="$(mktemp -d)"
trap 'rm -rf "$dir"' EXIT
cp "$archive" "$dir/$name"
printf '%s  %s\n' "$(sha256 "$dir/$name")" "$name" >"$dir/SHA256SUMS"

export PORTTY_VERSION="v$version"
export PORTTY_DOWNLOAD_BASE="file://$dir"
export PORTTY_BIN_DIR="$dir/bin"
if [ "$platform" = linux ]; then
	prefix="$dir/prefix"
	xdg="$dir/xdg"
	export PORTTY_PREFIX="$prefix" XDG_DATA_HOME="$xdg"
else
	app_dir="$dir/Applications"
	export PORTTY_APP_DIR="$app_dir"
fi

# Pipe the script in, as the one-liner does, to prove it does not read stdin.
# Pass the version as an option to exercise the option parser too.
cat scripts/install.sh | sh -s -- --version "$PORTTY_VERSION"

launcher="$dir/bin/portty"
[ -x "$launcher" ] || {
	echo "ERROR: $launcher was not installed" >&2
	exit 1
}
out="$(SDL_VIDEODRIVER=dummy "$launcher" --version 2>&1)" || {
	echo "ERROR: installed portty failed to start: $out" >&2
	exit 1
}
case "$out" in
*"$version"*) ;;
*)
	echo "ERROR: installed portty reports '$out', expected $version" >&2
	exit 1
	;;
esac
echo "installed portty reports: $out"

if [ "$platform" = linux ]; then
	find "$prefix/share/terminfo" -name portty-256color -print -quit | grep -q . || {
		echo "ERROR: bundle terminfo missing under $prefix" >&2
		exit 1
	}
	[ -f "$prefix/share/emacs/site-lisp/portty.el" ] || {
		echo "ERROR: emacs file missing under $prefix" >&2
		exit 1
	}
	desktop="$xdg/applications/portty.desktop"
	[ -f "$desktop" ] || {
		echo "ERROR: desktop entry was not installed" >&2
		exit 1
	}
	grep -qx "Exec=\"$prefix/bin/portty\"" "$desktop" || {
		echo "ERROR: desktop entry does not point at $prefix/bin/portty:" >&2
		cat "$desktop" >&2
		exit 1
	}
	[ -f "$xdg/icons/hicolor/scalable/apps/portty.svg" ] || {
		echo "ERROR: scalable icon was not installed" >&2
		exit 1
	}
else
	[ -f "$app_dir/Portty.app/Contents/Info.plist" ] || {
		echo "ERROR: Portty.app was not installed" >&2
		exit 1
	}
	find "$app_dir/Portty.app/Contents/Resources/share/terminfo" \
		-name portty-256color -print -quit | grep -q . || {
			echo "ERROR: Portty.app is missing bundled terminfo" >&2
			exit 1
		}
fi

export PORTTY_UNINSTALL=1
cat scripts/install.sh | sh
if [ "$platform" = linux ]; then
	[ ! -e "$prefix" ] || {
		echo "ERROR: uninstall left $prefix" >&2
		exit 1
	}
	[ ! -e "$xdg/applications/portty.desktop" ] || {
		echo "ERROR: uninstall left the desktop entry" >&2
		exit 1
	}
	[ ! -e "$xdg/icons/hicolor/scalable/apps/portty.svg" ] || {
		echo "ERROR: uninstall left the icon" >&2
		exit 1
	}
else
	[ ! -e "$app_dir/Portty.app" ] || {
		echo "ERROR: uninstall left Portty.app" >&2
		exit 1
	}
fi
[ ! -e "$launcher" ] || {
	echo "ERROR: uninstall left the launcher" >&2
	exit 1
}

# A tampered checksum must abort the install before anything is written.
bad="$dir/bad"
bad_prefix="$dir/bad-prefix"
mkdir -p "$bad"
cp "$dir/$name" "$bad/$name"
printf '0000000000000000000000000000000000000000000000000000000000000000  %s\n' "$name" >"$bad/SHA256SUMS"
export PORTTY_UNINSTALL=0 PORTTY_DOWNLOAD_BASE="file://$bad"
if [ "$platform" = linux ]; then
	export PORTTY_PREFIX="$bad_prefix"
else
	export PORTTY_APP_DIR="$dir/bad-Applications"
fi
if cat scripts/install.sh | sh 2>"$dir/bad.err"; then
	echo "ERROR: installer accepted a checksum mismatch" >&2
	exit 1
fi
grep -q 'checksum mismatch' "$dir/bad.err" || {
	echo "ERROR: tampered install did not fail on the checksum:" >&2
	cat "$dir/bad.err" >&2
	exit 1
}
[ ! -e "$bad_prefix" ] && [ ! -e "$dir/bad-Applications/Portty.app" ] || {
	echo "ERROR: tampered install wrote files" >&2
	exit 1
}

echo "installer test passed"
