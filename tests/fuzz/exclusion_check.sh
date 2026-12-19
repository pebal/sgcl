#!/bin/sh
# Whether the frees of 50 000 blocks allocated unmetered take nothing off the input's figure
# (tests/fuzz/exclusion_check.cpp says why; fuzz-mem review D2):
#
#   tests/fuzz/exclusion_check.sh
#
# Builds build-fuzz/bin/exclusion_check as run.sh builds a harness, runs it
# on the input "overflow" in the memory mode's report, and passes when the
# peak it gives is 1 MiB (1 048 576 bytes) or more.
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
out=$root/build-fuzz
SGCL_FUZZ_BUILD_ONLY=1 sh "$root/tests/fuzz/run.sh" tests/fuzz/exclusion_check.cpp || { echo "exclusion_check: the build failed" >&2; exit 2; }
input=$out/exclusion_check.input
log=$out/exclusion_check.log
printf 'overflow' > "$input"
SGCL_FUZZ_MEMORY=report "$out/bin/exclusion_check" -detect_leaks=0 "$input" > "$log" 2>&1
peak=$(sed -n 's/^sgcl_fuzz_memory .* unmanaged_peak=\([0-9]*\) .*/\1/p' "$log" | tail -1)
if [ -n "$peak" ] && [ "$peak" -ge 1048576 ]; then
    echo "exclusion_check: ok, a peak of $peak bytes"
    exit 0
fi
echo "exclusion_check: FAILED, a peak of ${peak:-nothing} bytes, under 1048576; $log" >&2
exit 1
