#!/bin/bash
# Verify a Windows bundle archive or extracted stage and export its executables.
set -eu
input="${1:?usage: $0 ZIP_OR_STAGE [DEST]}"
dest="${2:-}"

if [ -d "$input" ]; then
	stage="${input%/}/"
else
	if [ -z "$dest" ]; then
		dest="$(mktemp -d)"
		trap 'rm -rf "$dest"' EXIT
	fi
	mkdir -p "$dest"
	unzip -q "$input" -d "$dest"
	stages=("$dest"/*/)
	[ "${#stages[@]}" -eq 1 ] || {
		echo "ERROR: expected one bundle directory in $input" >&2
		exit 1
	}
	stage="${stages[0]}"
fi

exe="${stage}portty.exe"
launcher="${stage}porttyw.exe"
for file in "$exe" "$launcher" "${stage}portty.cmd" "${stage}README-PORTABLE.txt"; do
	test -f "$file" || {
		echo "ERROR: bundle is missing $file" >&2
		exit 1
	}
done
if find "$stage" -maxdepth 1 -iname '*.dll' ! -iname 'conpty.dll' -print -quit | grep -q .; then
	echo "ERROR: the Windows bundle ships non-ConPTY DLLs despite --enable-bundle:" >&2
	find "$stage" -maxdepth 1 -iname '*.dll' >&2
	exit 1
fi

for file in "${stage}conpty.dll" "${stage}OpenConsole.exe" "${stage}VERSION" \
	"${stage}LICENSE" "${stage}NOTICE.md"; do
	test -f "$file" || {
		echo "ERROR: bundle is missing $file" >&2
		exit 1
	}
done
packaged_conpty=$(sed -n 's/^version=//p' "${stage}VERSION")
pinned_conpty=$(sed -n 's/^CONPTY_VERSION=//p' data/conpty/conpty.lock)
if [ -z "$packaged_conpty" ] || [ "$packaged_conpty" != "$pinned_conpty" ]; then
	echo "ERROR: packaged ConPTY $packaged_conpty does not match the pin $pinned_conpty" >&2
	exit 1
fi
packaged_arch=$(sed -n 's/^arch=//p' "${stage}VERSION")
case "$(uname -m)" in
x86_64 | amd64) want_arch=x64 ;;
aarch64 | arm64) want_arch=arm64 ;;
*) want_arch=unknown ;;
esac
if [ "$packaged_arch" != "$want_arch" ]; then
	echo "ERROR: packaged ConPTY arch $packaged_arch does not match $want_arch" >&2
	exit 1
fi

subsystem() { objdump -p "$1" | awk '/^Subsystem/ { print $2; exit }'; }
app_subsystem=$(subsystem "$exe")
launcher_subsystem=$(subsystem "$launcher")
if [ "$app_subsystem" != "00000003" ]; then
	echo "ERROR: portty.exe is not a console-subsystem binary (got $app_subsystem)" >&2
	exit 1
fi
if [ "$launcher_subsystem" != "00000002" ]; then
	echo "ERROR: porttyw.exe is not a GUI-subsystem binary (got $launcher_subsystem)" >&2
	exit 1
fi

check_wide_string() {
	binary="$1"
	label="$2"
	literal="$3"
	if ! strings -e l "$binary" | grep -qx "$literal"; then
		echo "ERROR: $label carries no \"$literal\"" >&2
		exit 1
	fi
}
check_wide_string "$exe" portty.exe 'Chestso.Portty'
check_wide_string "$launcher" porttyw.exe 'Chestso.Portty'
check_wide_string "$exe" portty.exe 'porttyw.exe'

terminfo_dir="${stage}share/terminfo"
entry=$(find "$terminfo_dir" -type f -name portty-256color -print -quit)
if [ -z "$entry" ]; then
	echo "ERROR: the bundle carries no portty-256color entry; it contains:" >&2
	find "$terminfo_dir" -print >&2
	exit 1
fi
TERMINFO_DIRS="$terminfo_dir" infocmp portty-256color >/dev/null

timeout_bin=$(command -v timeout)
test -n "$timeout_bin"
system32="$(cygpath -u "${SYSTEMROOT:-C:\\Windows}")/System32"
if ! (cd "$stage" && PATH="$system32" "$timeout_bin" 60 "$exe" --version); then
	echo "ERROR: the packaged portty.exe did not start with only $system32 on PATH" >&2
	exit 1
fi

if [ -n "${GITHUB_ENV:-}" ]; then
	echo "PORTTY_PACKAGED_EXE=$exe" >>"$(cygpath -u "$GITHUB_ENV")"
	echo "PORTTY_PACKAGED_LAUNCHER=$launcher" >>"$(cygpath -u "$GITHUB_ENV")"
fi
