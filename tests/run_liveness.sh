#!/bin/sh
# Test the monitor's liveness accounting and self-exit contract without a
# kernel module and without any Thunderbolt hardware:
#
#   1. extract tb_liveness_update() verbatim from silk-tb-monitor.c (the
#      test exercises the real function, so it cannot drift from it);
#   2. compile it against the real protocol header (silk-tb-monitor.h)
#      and minimal userspace stubs (tests/liveness_support.h);
#   3. run the state-machine cases (tests/liveness_main.c);
#   4. probe live netlink once, to pin the ECONNREFUSED-without-module
#      assumption the accounting keys on.
#
# This proves the exit logic and the probe/trigger payload separation.
# It does NOT prove end-to-end delivery through a loaded module; that
# requires hardware and root - see THUNDERBOLT-DETECTION.md, section 6.
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tests="$repo_root/tests"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM

# Extract the function under test. Fail loudly if it is not found (e.g.
# renamed or restructured), so the test can never pass on stale code.
awk '/static.*tb_liveness_update\(/,/^}/' "$repo_root/silk-tb-monitor.c" > "$tmp/fn.c"
if [ ! -s "$tmp/fn.c" ]; then
    echo "run_liveness.sh: could not extract tb_liveness_update() from silk-tb-monitor.c" >&2
    exit 1
fi

# Concatenate with explicit newlines between parts, so a file missing a
# trailing newline cannot glue itself onto the next part.
{
	cat "$tests/liveness_support.h"
	printf '\n'
	cat "$tmp/fn.c"
	printf '\n'
	cat "$tests/liveness_main.c"
} > "$tmp/liveness_test.c"
${CC:-cc} -Wall -Wextra -O2 -I"$repo_root" -I"$tests" -o "$tmp/liveness_test" "$tmp/liveness_test.c"
"$tmp/liveness_test"