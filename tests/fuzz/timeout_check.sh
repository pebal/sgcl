#!/bin/sh
# Whether a slow input fails at libFuzzer's -timeout under the memory mode
# (tests/fuzz/timeout_check.cpp says why; close-txt2):
#
#   tests/fuzz/timeout_check.sh [timeout seconds, 5]
#
# Builds build-fuzz/bin/timeout_check as run.sh builds a harness, runs it
# on the input "slow" with -timeout, and passes when it ends with
# libFuzzer's timeout report within 3 x the timeout + 10 s; a run still
# going then is killed and the check fails (the hang).
set -u
timeout=${1:-5}
root=$(cd "$(dirname "$0")/../.." && pwd)
out=$root/build-fuzz
SGCL_FUZZ_BUILD_ONLY=1 sh "$root/tests/fuzz/run.sh" tests/fuzz/timeout_check.cpp || { echo "timeout_check: the build failed" >&2; exit 2; }
input=$out/timeout_check.input
log=$out/timeout_check.log
printf 'slow' > "$input"
start=$(date +%s)
"$out/bin/timeout_check" -timeout="$timeout" -artifact_prefix="$out/timeout_check." "$input" > "$log" 2>&1 &
pid=$!
cap=$((3 * timeout + 10))
waited=0
while kill -0 "$pid" 2>/dev/null && [ "$waited" -lt "$cap" ]; do
    sleep 1
    waited=$((waited + 1))
done
if kill -0 "$pid" 2>/dev/null; then
    kill -9 "$pid" 2>/dev/null
    echo "timeout_check: FAILED, still running after $cap s (-timeout=$timeout); $log" >&2
    exit 1
fi
wait "$pid"
status=$?
took=$(( $(date +%s) - start ))
if grep -q 'ERROR: libFuzzer: timeout' "$log"; then
    echo "timeout_check: ok, the timeout report after $took s (-timeout=$timeout, exit $status)"
    exit 0
fi
echo "timeout_check: FAILED, exit $status after $took s without a timeout report; $log" >&2
exit 1
