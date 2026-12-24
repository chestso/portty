#!/bin/bash
# Exercise a packaged binary through the script harness.
set -euo pipefail
exe="${1:?usage: $0 EXE}"
work="$(mktemp -d "${TMPDIR:-/tmp}/portty-script-tests.XXXXXX")"
trap 'rm -rf "$work"' EXIT

cat >"$work/pass.script" <<'EOF'
assert-contains "Hello macOS"
quit
EOF
cat >"$work/fail.script" <<'EOF'
assert-contains "definitely-not-there"
EOF
"$exe" -g 80x24 -d "Hello macOS" -S "$work/pass.script" >/dev/null 2>&1
if "$exe" -g 80x24 -d "Hello macOS" -S "$work/fail.script" >/dev/null 2>&1; then
	echo "ERROR: a failed script exited 0" >&2
	exit 1
fi
if "$exe" -g 80x24 -d "Hello macOS" -S "$work/no-such.script" >/dev/null 2>&1; then
	echo "ERROR: a missing script exited 0" >&2
	exit 1
fi

cat >"$work/await.script" <<EOF
wait 1.0
sendln exit 7
await-exit 5
assert-exit 7
dumpstate $work/await-exit.json
quit
EOF
for i in $(seq 1 10); do
	rm -f "$work/await-exit.json"
	rc=0
	"$exe" -g 80x24 -v -S "$work/await.script" \
		>"$work/await-exit.log" 2>&1 || rc=$?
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

# A selection pause must not stop SIGCHLD from resolving await-exit.
cat >"$work/pause.script" <<'EOF'
wait 1.0
mousemove 20 40
mousedown 20 40
sendln exit 7
mousemove 200 60
wait 3.0
mouseup 200 60
wait 0.3
mousedown 5 5
mouseup 5 5
wait 0.3
await-exit 5
assert-exit 7
quit
EOF
for i in $(seq 1 5); do
	rc=0
	"$exe" -g 80x24 -v -S "$work/pause.script" \
		>"$work/await-pause.log" 2>&1 || rc=$?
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
