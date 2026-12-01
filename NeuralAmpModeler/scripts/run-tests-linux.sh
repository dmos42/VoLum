#!/usr/bin/env bash

# Runs the doctest suite on Linux and decides the exit code itself.
#
# doctest exits non-zero whenever any case fails, but this port keeps a small,
# explicit baseline of cases that cannot pass on Linux (path-layout
# expectations written for the upstream dev tree, Windows-only chrome). The
# suite still runs every one of them; this script only tolerates the cases
# listed in tests/ci-allowed-failures-linux.txt. Anything else failing - or an
# allowlisted case that suddenly passes - exits non-zero, so the list can never
# silently rot in either direction.
#
# Usage: run-tests-linux.sh <path-to-NeuralAmpModeler-Tests>
#
# CI: the "Linux doctest" job of .github/workflows/linux-appimage.yml. Locally:
#   cmake -S NeuralAmpModeler/tests -B build/tests -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build/tests
#   bash NeuralAmpModeler/scripts/run-tests-linux.sh build/tests/NeuralAmpModeler-Tests

set -u

bin="${1:?usage: run-tests-linux.sh <path-to-NeuralAmpModeler-Tests>}"
[ -x "$bin" ] || {
  echo "run-tests-linux.sh: '$bin' is not executable" >&2
  exit 2
}
script_dir="$(cd "$(dirname "$0")" && pwd)"
allow="$script_dir/../tests/ci-allowed-failures-linux.txt"
[ -f "$allow" ] || {
  echo "run-tests-linux.sh: allowlist '$allow' is missing" >&2
  exit 2
}

# The rigs-root candidates are cwd-relative, so the suite's result depends on
# where it is launched from. Pin the repo root: here, and where CI runs it.
cd "$script_dir/../.." || exit 2

log="$(mktemp)"
trap 'rm -f "$log"' EXIT
# Some tests write raw bytes to stdout; strip to text so the awk parser below
# only ever sees lines.
"$bin" 2>&1 | strings >"$log"
grep -E 'doctest\. (test cases|assertions):' "$log" || true

# A case name is the last "TEST CASE:" line seen before an ERROR/FATAL line.
# doctest prints "TEST CASE:  <name>" (two spaces) and errors only under the
# case they belong to, so this reproduces its own grouping.
failed="$(awk '/TEST CASE:/{name=$0; sub(/^.*TEST CASE: */, "", name)} /ERROR: |FATAL ERROR:/{print name}' "$log" \
  | sort -u | sed '/^$/d')"
if [ -z "$failed" ]; then
  echo "run-tests-linux.sh: every case passed"
  exit 0
fi

allowed="$(grep -vE '^\s*(#|$)' "$allow" | sort -u)"
unexpected="$(comm -23 <(printf '%s\n' "$failed") <(printf '%s\n' "$allowed"))"
stale="$(comm -13 <(printf '%s\n' "$failed") <(printf '%s\n' "$allowed"))"

if [ -n "$unexpected" ]; then
  echo "run-tests-linux.sh: FAILURES outside the allowed baseline:" >&2
  printf '%s\n' "$unexpected" >&2
  echo "(the full suite log follows)" >&2
  cat "$log" >&2
  exit 1
fi
if [ -n "$stale" ]; then
  echo "run-tests-linux.sh: these allowlisted cases now PASS - remove them from ci-allowed-failures-linux.txt:" >&2
  printf '%s\n' "$stale" >&2
  exit 1
fi
echo "run-tests-linux.sh: only allowlisted baseline cases failed:"
printf '%s\n' "$failed"
exit 0
