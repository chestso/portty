#!/bin/bash
# Show the automake test logs after a failed test run.
set -u
dir="${1:-build/tests}"
cat "$dir/test-suite.log" 2>/dev/null || true
for f in "$dir"/test_*.log; do
	[ -f "$f" ] || continue
	echo "=== $f"
	cat "$f"
done
