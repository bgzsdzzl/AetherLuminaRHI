#!/usr/bin/env bash
# Strict CTest result verification: exact pass count, no skipped tests,
# minimum assertion counts, and proof of real GPU rendering when requested.
set -euo pipefail

build_dir="$1"
min_core="$2"
min_render="$3"
require_gpu="${4:-0}"
log="$RUNNER_TEMP/rhi-ctest-verbose.log"

fail() { echo "TEST VERIFICATION FAILED: $*" >&2; cat "$log" >&2; exit 1; }

ctest --test-dir "$build_dir" -V --no-tests=error > "$log" 2>&1 || fail "ctest returned non-zero"

grep -Eq '100% tests passed(, 0 tests failed)? out of 2' "$log" || fail "expected 2/2 passing tests"
if grep -qE '\*\*\*(Not Run|Failed|Timeout)' "$log"; then
    fail "a test was not run, failed or timed out"
fi

clean="$(sed -E 's/^[0-9]+: //' "$log")"
core_line="$(echo "$clean" | grep -oE '\[core\] [0-9]+ checks, 0 failures' | tail -n 1)" || fail "missing clean core result line"
render_line="$(echo "$clean" | grep -oE '\[render\] [0-9]+ checks, 0 failures' | tail -n 1)" || fail "missing clean render result line"

core_checks="$(echo "$core_line" | sed -E 's/^\[core\] ([0-9]+) checks, 0 failures$/\1/')"
render_checks="$(echo "$render_line" | sed -E 's/^\[render\] ([0-9]+) checks, 0 failures$/\1/')"
echo "$core_line"
echo "$render_line"

[ "$core_checks" -ge "$min_core" ] || fail "core checks $core_checks < $min_core"
[ "$render_checks" -ge "$min_render" ] || fail "render checks $render_checks < $min_render"

if [ "$require_gpu" = "1" ]; then
    echo "$clean" | grep -q '^=== backend=' || fail "no GPU backend was exercised"
    echo "$clean" | grep -qE '^triangle: lit=[0-9]+' || fail "no rendered pixel proof"
    if echo "$clean" | grep -qE 'readback unavailable|readback map failed|STRICT_SKIP|FAIL '; then
        fail "strict mode encountered a skipped check"
    fi
fi

echo "TEST VERIFICATION PASSED (core=$core_checks render=$render_checks)"
