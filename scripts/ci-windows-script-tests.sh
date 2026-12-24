#!/bin/bash
# Exercise the packaged Windows binary through the script harness.
set -eu
exe="${1:?usage: $0 EXE}"
work="$PWD/build/smoke"
mkdir -p "$work"

rm -f "$work/child_ran.txt" "$work/selection.json"
cat >"$work/select.script" <<'EOF'
wait 2.0
sendln echo SMOKE_MARKER_OK > build/smoke/child_ran.txt
wait 2.5
mousemove 20 40
mousedown 20 40
mousemove 200 40
mousemove 200 60
mouseup 200 60
wait 0.3
dumpstate build/smoke/selection.json
quit
EOF
"$exe" -S "$work/select.script"
grep -q SMOKE_MARKER_OK "$work/child_ran.txt"
test -s "$work/selection.json"
grep -q '"selection": {' "$work/selection.json"

cat >"$work/pass.script" <<'EOF'
assert-contains "Hello Windows"
quit
EOF
cat >"$work/fail.script" <<'EOF'
assert-contains "definitely-not-there"
EOF
exe_win=$(cygpath -w "$exe")
{
	printf '@echo off\r\n'
	printf '"%s" -d "Hello Windows" -S "%s" >nul 2>nul\r\n' "$exe_win" "$(cygpath -w "$work/pass.script")"
	printf 'echo PASS_EXIT:%%errorlevel%%\r\n'
	printf '"%s" -d "Hello Windows" -S "%s" >nul 2>nul\r\n' "$exe_win" "$(cygpath -w "$work/fail.script")"
	printf 'echo FAIL_EXIT:%%errorlevel%%\r\n'
	printf '"%s" -d "Hello Windows" -S "%s" >nul 2>nul\r\n' "$exe_win" "$(cygpath -w "$work/no-such.script")"
	printf 'echo LOAD_EXIT:%%errorlevel%%\r\n'
} >"$work/status.bat"
cmd_out=$(cmd //c "$(cygpath -w "$work/status.bat")")
printf '%s\n' "$cmd_out"
printf '%s\n' "$cmd_out" | grep -q '^PASS_EXIT:0' ||
	{
		echo "ERROR: a passing script exited nonzero" >&2; exit 1
	}
printf '%s\n' "$cmd_out" | grep -q '^FAIL_EXIT:1' ||
	{
		echo "ERROR: a failed script did not exit 1" >&2; exit 1
	}
printf '%s\n' "$cmd_out" | grep -q '^LOAD_EXIT:1' ||
	{
		echo "ERROR: a missing script did not exit 1" >&2; exit 1
	}

cat >"$work/await.script" <<'EOF'
wait 1.0
sendln exit 7
await-exit 5
assert-exit 7
dumpstate build/smoke/await-exit.json
quit
EOF
for i in $(seq 1 10); do
	rm -f "$work/await-exit.json"
	rc=0
	echo "RUN $i START" >&2
	"$exe" -g 80x24 -v -S "$work/await.script" \
		>"$work/await-exit.log" 2>&1 || rc=$?
	echo "RUN $i END rc=$rc" >&2
	if [ "$rc" -ne 0 ]; then
		echo "ERROR: portty exited $rc (run $i)" >&2
		cat "$work/await-exit.log" >&2
		exit 1
	fi
	grep -q "await-exit: child exited with 7" "$work/await-exit.log" ||
		{
			echo "ERROR: await-exit did not see the child exit (run $i)" >&2
			cat "$work/await-exit.log" >&2; exit 1
		}
	grep -q "OK: child exit status 7" "$work/await-exit.log" ||
		{
			echo "ERROR: assert-exit did not run (run $i)" >&2
			cat "$work/await-exit.log" >&2; exit 1
		}
	test -s "$work/await-exit.json" ||
		{
			echo "ERROR: the script stopped before the dump (run $i)" >&2; exit 1
		}
done

cat >"$work/pause.script" <<'EOF'
wait 1.0
mousemove 20 40
mousedown 20 40
sendln exit 7
mousemove 200 60
await-exit 5
assert-exit 7
mouseup 200 60
quit
EOF
for i in $(seq 1 5); do
	rc=0
	echo "PAUSE RUN $i START" >&2
	"$exe" -g 80x24 -v -S "$work/pause.script" \
		>"$work/await-pause.log" 2>&1 || rc=$?
	echo "PAUSE RUN $i END rc=$rc" >&2
	if [ "$rc" -ne 0 ]; then
		echo "ERROR: portty exited $rc while paused (run $i)" >&2
		cat "$work/await-pause.log" >&2
		exit 1
	fi
	grep -q "OK: child exit status 7" "$work/await-pause.log" ||
		{
			echo "ERROR: await-exit did not run while paused (run $i)" >&2
			cat "$work/await-pause.log" >&2; exit 1
		}
done
