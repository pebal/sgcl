#!/bin/sh
# Whether an input's figure in the memory mode is the same alone and after
# inputs that left blocks and garbage behind, and whether memory taken or
# given back off the harness's thread is weighed (tests/fuzz/position_check.cpp
# says why; fix-fuzz-memory-meter):
#
#   tests/fuzz/position_check.sh
#
# Builds build-fuzz/bin/position_check as run.sh builds a harness and passes when
#   - the report (SGCL_FUZZ_MEMORY=report) gives "work" an unmanaged peak of
#     its block of 4 MiB (4 194 304 bytes) up to 64 KiB more both alone and
#     as the 13th input of one process, after "leave" and "garbage" six times
#     each, the two within 64 KiB of each other and with the same managed
#     bytes: the 64 KiB is room for what the collection and the std::thread
#     inside the input allocate and still hold (at most 112 bytes measured:
#     4 194 376 alone, 4 194 416 as the 13th), far below the 1 MiB the old
#     meter lost alone (3 145 800 and 3 145 792);
#   - in that run the first "work" says that every block of the garbage
#     (six inputs, each run as many times as the report says, runs=: twice
#     at least, three times while over the default bound, which each one's
#     2 MiB is) was freed during it, so that the garbage truly outlived its
#     inputs;
#   - the report gives "mthread" at least 4 MiB of managed memory, all of it
#     made on a std::thread;
#   - the check (SGCL_FUZZ_MEMORY=1) with a bound of 3.5 MiB stops "work"
#     alone, after six "garbage" alone (blocks freed by the collection),
#     after six "leave" alone (blocks freed on a std::thread), and stops
#     "mthread" ("leave" and "garbage" hold 2 MiB, within the bound).
# The meter of 6d1c12335 fails every point but the garbage's count; that of
# 4c3a63c75 (before the review's F2) weighed "mthread" at 0 bytes.
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
out=$root/build-fuzz
SGCL_FUZZ_BUILD_ONLY=1 sh "$root/tests/fuzz/run.sh" tests/fuzz/position_check.cpp || { echo "position_check: the build failed" >&2; exit 2; }
dir=$out/position_check
mkdir -p "$dir"
for i in leave garbage work mthread; do
    printf '%s' "$i" > "$dir/$i"
done
before=""
for i in 1 2 3 4 5 6; do
    before="$before $dir/leave $dir/garbage"
done
bin=$out/bin/position_check
failed=0
fail() {
    echo "position_check: FAILED, $1" >&2
    failed=1
}

# the report's figures of the last input of a run: unmanaged_peak managed
figures() {
    sed -n 's/^sgcl_fuzz_memory .* unmanaged_peak=\([0-9]*\) .* managed=\([0-9]*\) .*/\1 \2/p' "$1" | tail -1
}
SGCL_FUZZ_MEMORY=report "$bin" -detect_leaks=0 "$dir/work" > "$dir/alone.log" 2>&1
SGCL_FUZZ_MEMORY=report "$bin" -detect_leaks=0 $before "$dir/work" > "$dir/after.log" 2>&1
set -- $(figures "$dir/alone.log") $(figures "$dir/after.log")
if [ $# -ne 4 ]; then
    fail "no report of \"work\" ($dir/alone.log, $dir/after.log)"
else
    alone=$1 alone_managed=$2 after=$3 after_managed=$4
    echo "position_check: \"work\" alone: unmanaged peak $alone, managed $alone_managed; 13th: unmanaged peak $after, managed $after_managed"
    block=4194304
    room=65536
    for v in "$alone" "$after"; do
        if [ "$v" -lt "$block" ] || [ "$v" -gt $((block + room)) ]; then
            fail "an unmanaged peak of $v, not within [$block, $((block + room))]"
        fi
    done
    d=$((alone - after))
    [ "$d" -lt 0 ] && d=$((-d))
    [ "$d" -gt "$room" ] && fail "alone and 13th $d bytes apart, more than $room"
    [ "$alone_managed" != "$after_managed" ] && fail "managed $alone_managed alone, $after_managed as the 13th"
fi
garbage=$(grep '^position_check: garbage freed' "$dir/after.log" | head -1)
made=$(sed -n 's/^sgcl_fuzz_memory size=7 .* runs=\([0-9]*\) .*/\1/p' "$dir/after.log" | awk '{ n += $1 } END { print n + 0 }')
echo "$garbage (the first run of the 13th; $made garbage made)"
case "$garbage" in
    *"in work $made,"*) [ "$made" -ge 12 ] || fail "the report ran the six \"garbage\" $made times, fewer than twice each ($dir/after.log)" ;;
    *) fail "the garbage was not all freed during \"work\" ($dir/after.log)" ;;
esac

SGCL_FUZZ_MEMORY=report "$bin" -detect_leaks=0 "$dir/mthread" > "$dir/mthread.log" 2>&1
set -- $(figures "$dir/mthread.log")
echo "position_check: \"mthread\": managed ${2:-nothing}"
if [ $# -ne 2 ] || [ "$2" -lt 4194304 ]; then
    fail "\"mthread\" weighed ${2:-nothing} bytes of managed memory, under 4194304 ($dir/mthread.log)"
fi

# the check: a bound of 1 x the input + 3.5 MiB stops "work" and "mthread" wherever they run
garbage6="" leave6=""
for i in 1 2 3 4 5 6; do
    garbage6="$garbage6 $dir/garbage"
    leave6="$leave6 $dir/leave"
done
for position in alone garbage leave mthread; do
    case $position in
        alone) set -- "$dir/work"; n=4 ;;
        garbage) set -- $garbage6 "$dir/work"; n=4 ;;
        leave) set -- $leave6 "$dir/work"; n=4 ;;
        mthread) set -- "$dir/mthread"; n=7 ;;
    esac
    SGCL_FUZZ_MEMORY=1 SGCL_FUZZ_MEMORY_UNIT=input SGCL_FUZZ_MEMORY_RATIO=1 SGCL_FUZZ_MEMORY_TOTAL_RATIO=0 SGCL_FUZZ_MEMORY_SLACK=3584K \
        "$bin" -detect_leaks=0 "$@" > "$dir/check-$position.log" 2>&1
    if ! grep -q "^sgcl fuzz memory: an input of $n bytes .* held a peak" "$dir/check-$position.log"; then
        fail "the check let it through ($position; $dir/check-$position.log)"
    fi
done
if [ "$failed" = 0 ]; then
    echo "position_check: ok"
fi
exit "$failed"
