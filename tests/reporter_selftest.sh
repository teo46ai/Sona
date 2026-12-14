#!/usr/bin/env bash
# Self test of the test-server-linux.sh reporter: controlled failures must appear as FAILED in the matrix
# and the script must exit non zero. No build.
set -uo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

out="$(SONA_TEST_SELFTEST=1 SONA_TEST_WORK="$tmp" bash "$HERE/scripts/test-server-linux.sh" 2>&1)"
rc=$?
bad=0
check() { if grep -q -E "$1" <<<"$out"; then echo "ok   $2"; else echo "FAIL $2"; bad=1; fi; }

[ "$rc" -ne 0 ] && echo "ok   non-zero exit code ($rc)" || { echo "FAIL exit code 0"; bad=1; }
check 'gecmesi-gereken +PASSED'                      "successful step PASSED"
check 'kalmasi-gereken +FAILED .*exit 1'         "pipeline error says FAILED with the real code"
check 'hatadan-sonra-gecen +PASSED'                  "successful step after a failure PASSED"
check 'ikinci-kalan +FAILED .*exit 7'            "second failure also FAILED"
check 'atlanmasi-gereken +SKIPPED'                  "skipped step listed separately"
check 'TOTAL: passed 2, failed 2, skipped 1'     "toplamlar"
check 'RESULT: FAILED'                            "overall result FAILED"

# The matrix must be printed on a build error too and the run counted as failed
out="$(SONA_TEST_WORK="$tmp/build" bash "$HERE/scripts/test-server-linux.sh" "$tmp/yok" 2>&1)"
rc=$?
[ "$rc" -ne 0 ] && echo "ok   exit $rc on a build error" || { echo "FAIL exit 0 on a build error"; bad=1; }
check 'build +FAILED'                          "build error in the matrix"
check 'run stopped early'                         "early stop reported"

[ "$bad" -eq 0 ] && echo "REPORTER SELF TEST PASSED" || { echo "REPORTER SELF TEST FAILED"; exit 1; }
