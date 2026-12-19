#!/bin/sh
# Whether the memory mode refuses an input only for a cost that repeats in its
# runs (tests/fuzz/late_thread_check.cpp says why; package 1376):
#
#   tests/fuzz/late_thread_check.sh
#
# Builds build-fuzz/bin/late_thread_check as run.sh builds a harness, or runs
# the binary SGCL_FUZZ_BINARY names (one built so, as the build seat hands a
# harness over), with the memory mode's default bound (64 x the input +
# 1 MiB), in its check:
#   - on the input "late", whose first two runs each hold 1.5 MiB on a
#     thread of their own and whose later runs hold nothing: passes when the
#     run ends with status 0, the meter's re-runs having found a run under
#     the bound;
#   - on the control "always", whose every run holds 1.5 MiB: passes when the
#     run ends with the meter's refusal.
# And in the report, whose over= is the check's verdict whatever
# SGCL_FUZZ_MEMORY_RUNS asks (fix round 1 of package 1376): "late" with 1
# and 2 runs asked reads over=0 (the report runs it a third time, as the
# check does), "always" with 1 reads over=1.
# The inputs and logs go to SGCL_FUZZ_CHECK_DIR (build-fuzz without it).
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
out=$root/build-fuzz
bin=${SGCL_FUZZ_BINARY:-}
if [ -z "$bin" ]; then
    SGCL_FUZZ_BUILD_ONLY=1 sh "$root/tests/fuzz/run.sh" tests/fuzz/late_thread_check.cpp || { echo "late_thread_check: the build failed" >&2; exit 2; }
    bin=$out/bin/late_thread_check
fi
dir=${SGCL_FUZZ_CHECK_DIR:-$out}
mkdir -p "$dir"
# the default bound, whatever the caller's environment holds
run() {
    printf '%s' "$1" > "$dir/late_thread_check.$1.input"
    SGCL_FUZZ_MEMORY=1 SGCL_FUZZ_MEMORY_UNIT=input SGCL_FUZZ_MEMORY_RATIO=64 SGCL_FUZZ_MEMORY_TOTAL_RATIO=0 \
        SGCL_FUZZ_MEMORY_SLACK=1M "$bin" -detect_leaks=0 -artifact_prefix="$dir/late_thread_check.$1." \
        "$dir/late_thread_check.$1.input" > "$dir/late_thread_check.$1.log" 2>&1
}
failed=0
run late
status=$?
if [ "$status" -eq 0 ] && ! grep -q 'sgcl fuzz memory: an input of' "$dir/late_thread_check.late.log"; then
    echo "late_thread_check: ok, a one-time cost of two runs did not refuse the input"
else
    echo "late_thread_check: FAILED, the input \"late\" ended with status $status; $dir/late_thread_check.late.log" >&2
    failed=1
fi
run always
status=$?
if [ "$status" -ne 0 ] && grep -q 'sgcl fuzz memory: an input of 6 bytes' "$dir/late_thread_check.always.log"; then
    echo "late_thread_check: ok, the control's cost that repeats was refused (status $status)"
else
    echo "late_thread_check: FAILED, the control \"always\" was not refused (status $status); $dir/late_thread_check.always.log" >&2
    failed=1
fi
report() {
    SGCL_FUZZ_MEMORY=report SGCL_FUZZ_MEMORY_RUNS=$2 SGCL_FUZZ_MEMORY_UNIT=input SGCL_FUZZ_MEMORY_RATIO=64 \
        SGCL_FUZZ_MEMORY_TOTAL_RATIO=0 SGCL_FUZZ_MEMORY_SLACK=1M "$bin" -detect_leaks=0 \
        -artifact_prefix="$dir/late_thread_check.$1.report$2." "$dir/late_thread_check.$1.input" \
        > "$dir/late_thread_check.$1.report$2.log" 2>&1
    grep '^sgcl_fuzz_memory size=' "$dir/late_thread_check.$1.report$2.log" | sed -n 's/.* over=\([01]\) .*/\1/p'
}
for case in "late 1 0" "late 2 0" "always 1 1"; do
    set -- $case
    verdict=$(report "$1" "$2")
    if [ "$verdict" = "$3" ]; then
        echo "late_thread_check: ok, the report of \"$1\" with SGCL_FUZZ_MEMORY_RUNS=$2 reads over=$3"
    else
        echo "late_thread_check: FAILED, the report of \"$1\" with SGCL_FUZZ_MEMORY_RUNS=$2 reads over=$verdict, not $3; $dir/late_thread_check.$1.report$2.log" >&2
        failed=1
    fi
done
exit "$failed"
