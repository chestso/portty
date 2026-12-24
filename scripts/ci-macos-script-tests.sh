#!/bin/bash
# Exercise the packaged macOS binary through the script harness.
set -eu
exe="${1:?usage: $0 EXE}"
work="$(mktemp -d "${TMPDIR:-/tmp}/portty-macos-tests.XXXXXX")"
trap 'rm -rf "$work"' EXIT

cat >"$work/pass.script" <<'EOF'
assert-contains "Hello macOS"
quit
EOF
cat >"$work/fail.script" <<'EOF'
assert-contains "definitely-not-there"
EOF
"$exe" -g 80x24 -d "Hello macOS" -S "$work/pass.script"
if "$exe" -g 80x24 -d "Hello macOS" -S "$work/fail.script"; then
	echo "ERROR: a failed script exited 0" >&2
	exit 1
fi
if "$exe" -g 80x24 -d "Hello macOS" -S "$work/no-such.script"; then
	echo "ERROR: a missing script exited 0" >&2
	exit 1
fi

cat >"$work/await.script" <<'EOF'
wait 1.0
sendln exit 7
await-exit 5
assert-exit 7
dumpstate WORK/await-exit.json
quit
EOF
sed -i '' "s|WORK|$work|g" "$work/await.script"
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

# A selection pause must not stop SIGCHLD from resolving await-exit; macOS
# shells can sit in ps state E until the paused reader resumes.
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
	echo "PAUSE RUN $i START" >&2
	"$exe" -g 80x24 -v -S "$work/pause.script" \
		>"$work/await-pause.log" 2>&1 &
	app=$!
	sleep 3
	child=$(sed -n 's/.*child_pid=\([0-9][0-9]*\).*/\1/p' "$work/await-pause.log" | head -1)
	if [ -n "$child" ]; then
		ps -o pid,ppid,pgid,tpgid,stat,wchan,command -p "$child" ||
			echo "child $child has already gone" >&2
		echo "---- threads" >&2
		ps -M -p "$child" 2>&1 | head -20 || true
		echo "---- fds" >&2
		lsof -p "$child" 2>&1 | head -20 || true
		echo "---- sample" >&2
		sample "$child" 1 -file "$work/portty-child-sample.txt" 2>&1 | tail -5 || true
		sed -n '1,60p' "$work/portty-child-sample.txt" 2>/dev/null ||
			echo "no sample file" >&2
	else
		echo "no child pid in the log yet" >&2
	fi
	wait "$app" || rc=$?
	echo "PAUSE RUN $i END rc=$rc" >&2
	if [ "$rc" -ne 0 ]; then
		echo "ERROR: portty exited $rc while paused (run $i)" >&2
		cat "$work/await-pause.log" >&2
		echo "---- last unpaused run (loop 1, iteration 10):" >&2
		tail -25 "$work/await-exit.log" >&2
		exit 1
	fi
	grep -q "OK: child exit status 7" "$work/await-pause.log" ||
		{
			echo "ERROR: await-exit did not run while paused (run $i)" >&2
			cat "$work/await-pause.log" >&2; exit 1
		}
done
