#!/bin/bash
# Check the packaged Windows binaries' stdio, exit codes and .cmd launcher.
set -eu
exe="${1:?usage: $0 EXE LAUNCHER}"
launcher="${2:?usage: $0 EXE LAUNCHER}"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

check_stdio() {
	binary="$1"
	label="$2"
	if ! "$binary" -V | grep -q '^portty '; then
		echo "ERROR: $label lost its output when writing to a pipe" >&2
		return 1
	fi
	if ! "$binary" -V >"$work/version.txt"; then
		echo "ERROR: $label failed when writing to a file" >&2
		return 1
	fi
	if ! grep -q '^portty ' "$work/version.txt"; then
		echo "ERROR: $label redirected nothing into a file" >&2
		return 1
	fi
	out=$("$binary" -V) || {
		echo "ERROR: $label failed under command substitution" >&2
		return 1
	}
	case "$out" in
	portty*) ;;
	*)
		echo "ERROR: $label lost its output under command substitution" >&2
		return 1
		;;
	esac
}
check_stdio "$exe" portty.exe
check_stdio "$launcher" porttyw.exe

if "$exe" --no-such-flag >"$work/bad.out" 2>"$work/bad.err"; then
	echo "ERROR: portty.exe --no-such-flag exited 0" >&2
	exit 1
fi
grep -q 'Usage:' "$work/bad.out" "$work/bad.err"
if "$launcher" --no-such-flag >/dev/null 2>&1; then
	echo "ERROR: porttyw.exe --no-such-flag exited 0" >&2
	exit 1
fi

win_exe=$(cygpath -w "$exe")
win_launcher=$(cygpath -w "$launcher")
{
	printf '@echo off\r\n'
	printf '"%s" -V\r\n' "$win_exe"
	printf 'echo APP_EXIT:%%errorlevel%%\r\n'
	printf '"%s" --no-such-flag >nul 2>nul\r\n' "$win_launcher"
	printf 'echo LAUNCHER_BADFLAG_EXIT:%%errorlevel%%\r\n'
} >"$work/status.bat"
cmd_out=$(cd "$work" && cmd //c "$(cygpath -w "$work/status.bat")")
printf '%s\n' "$cmd_out"
printf '%s\n' "$cmd_out" | grep -q '^portty ' ||
	{
		echo "ERROR: cmd lost portty.exe's output" >&2; exit 1
	}
printf '%s\n' "$cmd_out" | grep -q '^APP_EXIT:0' ||
	{
		echo "ERROR: cmd saw the wrong status for portty.exe -V" >&2; exit 1
	}
printf '%s\n' "$cmd_out" | grep -q '^LAUNCHER_BADFLAG_EXIT:1' ||
	{
		echo "ERROR: the launcher did not propagate a nonzero status to cmd" >&2; exit 1
	}

win_cmd="${win_launcher%porttyw.exe}portty.cmd"
{
	printf '@echo off\r\n'
	printf 'call "%s" -V\r\n' "$win_cmd"
	printf 'echo PORTTY_CMD_EXIT:%%errorlevel%%\r\n'
	printf 'call "%s" --no-such-flag >nul 2>nul\r\n' "$win_cmd"
	printf 'echo PORTTY_CMD_BADFLAG_EXIT:%%errorlevel%%\r\n'
} >"$work/porttycmd.bat"
cmd_out=$(cd "$work" && cmd //c "$(cygpath -w "$work/porttycmd.bat")")
printf '%s\n' "$cmd_out"
printf '%s\n' "$cmd_out" | grep -q '^portty ' ||
	{
		echo "ERROR: the bundled portty.cmd produced no version line" >&2; exit 1
	}
printf '%s\n' "$cmd_out" | grep -q '^PORTTY_CMD_EXIT:0' ||
	{
		echo "ERROR: the bundled portty.cmd did not report portty's status" >&2; exit 1
	}
printf '%s\n' "$cmd_out" | grep -q '^PORTTY_CMD_BADFLAG_EXIT:1' ||
	{
		echo "ERROR: the bundled portty.cmd reported success for a bad flag" >&2; exit 1
	}
