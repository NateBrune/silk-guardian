#!/bin/sh
# Test the Thunderbolt uevent filter in silk-tb-monitor.c without a kernel
# build and without any Thunderbolt hardware:
#
#   1. extract field_equals() and thunderbolt_uevent() verbatim from
#      silk-tb-monitor.c (the test exercises the real functions, so they
#      cannot drift from them);
#   2. compile it against minimal userspace stubs
#      (tests/uevent_parse_support.h);
#   3. run synthetic uevent payloads through it
#      (tests/uevent_parse_main.c).
#
# This proves the filter's parsing logic. It does NOT prove that the
# kernel emits Thunderbolt uevents on hotplug - that requires real
# hardware; see THUNDERBOLT-DETECTION.md, section 6, for the recipe.
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tests="$repo_root/tests"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM

# Extract the function under test. Fail loudly if it is not found (e.g.
# renamed or restructured), so the test can never pass on stale code.
awk '/static.*field_equals\(/,/^}/' "$repo_root/silk-tb-monitor.c" > "$tmp/helper.c"
awk '/static.*thunderbolt_uevent\(/,/^}/' "$repo_root/silk-tb-monitor.c" > "$tmp/fn.c"
if [ ! -s "$tmp/helper.c" ] || [ ! -s "$tmp/fn.c" ]; then
    echo "run_uevent_parse.sh: could not extract field_equals()/thunderbolt_uevent() from silk-tb-monitor.c" >&2
    exit 1
fi

cat "$tests/uevent_parse_support.h" "$tmp/helper.c" "$tmp/fn.c" "$tests/uevent_parse_main.c" > "$tmp/parse_test.c"
${CC:-cc} -Wall -Wextra -O2 -I"$tests" -o "$tmp/parse_test" "$tmp/parse_test.c"
"$tmp/parse_test"
