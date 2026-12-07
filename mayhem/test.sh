#!/usr/bin/env bash
# mayhem/test.sh — RUN upstream's own gtests (src/test/config_test.cpp, property_test.cpp,
# uniform_string_stream_test.cpp),
# built by mayhem/build.sh with normal flags, and report their assertion results as CTRF.
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${SRC:=/mayhem}"
cd "$SRC"

emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

passed=0; failed=0
# Each binary declares how many tests it has (gtest_list_tests is not used: a neutered binary
# lists nothing). The expected counts come from the TEST() macros in the upstream sources, so a
# binary that runs fewer tests than its source declares counts the missing ones as failed.
for t in config_test property_test uniform_string_stream_test; do
  bin="build/mayhem-test/$t"
  expected=$(grep -c '^TEST(' "src/test/$t.cpp")
  if [ ! -x "$bin" ]; then
    echo "test.sh: $bin missing (build.sh should have built it)" >&2
    failed=$(( failed + expected )); continue
  fi
  out=$(QT_QPA_PLATFORM=offscreen "$bin" 2>&1); rc=$?
  echo "$out"
  ok=$(printf '%s\n' "$out" | grep -c '^\[       OK \]' || true)
  bad=$(printf '%s\n' "$out" | grep -c '^\[  FAILED  \] [A-Za-z_]*\.[A-Za-z_]* ' || true)
  missing=$(( expected - ok - bad )); [ "$missing" -lt 0 ] && missing=0
  [ "$rc" -ne 0 ] && [ "$bad" -eq 0 ] && [ "$missing" -eq 0 ] && bad=1
  passed=$(( passed + ok )); failed=$(( failed + bad + missing ))
done
emit_ctrf "gtest" "$passed" "$failed" 0
