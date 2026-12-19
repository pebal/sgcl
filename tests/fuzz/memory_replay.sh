#!/bin/sh
# The memory of a harness over a corpus, no fuzzing (DESIGN 556): every file
# run in the memory mode's report (tests/fuzz/memory.cpp: twice at least, the
# amounts of the run with the smallest peak, the check's verdict), then the
# worst inputs by peak per input byte, by peak and by total per input byte, and how
# many pass the harness's bound (tests/fuzz/memory_bounds.txt, as run.sh
# reads it; memory.cpp decides each input):
#
#   tests/fuzz/memory_replay.sh tests/encoding/fuzz/xpath_fuzz.cpp [dirs or files...]
#
# Without dirs: build-fuzz/corpus/<name>/ and the harness's seeds/<name>/.
# The harness is built by run.sh, with the libraries of its includes
# (libs.sh). SGCL_FUZZ_TOP is the number of
# inputs listed (10). The table goes to stdout, every input's line to
# build-fuzz/logs/<name>.memory.txt (size peak total unmanaged_peak
# unmanaged_total managed output over file). An input that crashes ends its batch of
# files (200 per process) and is named in the log.
set -u
src=$1
shift
root=$(cd "$(dirname "$0")/../.." && pwd)
name=$(basename "$src" _fuzz.cpp)
out=$root/build-fuzz
mkdir -p "$out/logs"
. "$root/tests/fuzz/libs.sh"
SGCL_FUZZ_BUILD_ONLY=1 sh "$root/tests/fuzz/run.sh" "$src" 0 > "$out/logs/$name.build.log" 2>&1 || {
    echo "$name: the build failed (build-fuzz/logs/$name.build.log)"
    exit 1
}
if [ $# -eq 0 ]; then
    set -- "$out/corpus/$name"
    seeds=$(dirname "$root/$src")/seeds/$name
    [ -d "$seeds" ] && set -- "$@" "$seeds"
fi
sgcl_fuzz_memory_bounds "$root" "$src"
bound="${SGCL_FUZZ_MEMORY_UNIT:-input} unit, peak ${SGCL_FUZZ_MEMORY_RATIO:-64} x, total ${SGCL_FUZZ_MEMORY_TOTAL_RATIO:-0} x (0: unchecked), slack ${SGCL_FUZZ_MEMORY_SLACK:-1M}"
top=${SGCL_FUZZ_TOP:-10}
raw=$out/logs/$name.memory.raw
table=$out/logs/$name.memory.txt
# libFuzzer given files runs each once: "Running: <file>", then the
# report's line of that input
find "$@" -type f 2>/dev/null | sort | SGCL_FUZZ_MEMORY=report xargs -n 200 "$out/bin/$name" -detect_leaks=0 -rss_limit_mb=4096 -timeout=30 > "$raw" 2>&1
awk -v root="$root" '
    /^Running: / { file = substr($0, 10) }
    /^sgcl_fuzz_memory / {
        for (i = 2; i <= NF; ++i) { split($i, kv, "="); v[kv[1]] = kv[2] }
        sub("^" root "/", "", file)
        print v["size"], v["peak"], v["total"], v["unmanaged_peak"], v["unmanaged_total"], v["managed"], v["output"], v["over"], file
        file = "?"
    }
' "$raw" > "$table"
crashed=$(grep -c '^==[0-9]*==ERROR\|^==[0-9]*== ERROR\|deadly signal' "$raw")
inputs=$(wc -l < "$table" | tr -d ' ')
over=$(awk '$8 == 1 { ++n } END { print n + 0 }' "$table")
echo "$name: $inputs inputs, $over above the bound ($bound), $crashed crashed (build-fuzz/logs/$name.memory.raw)"
echo "  by peak per input byte (size peak total unmanaged_peak unmanaged_total managed output over file):"
awk '{ printf "%.1f %s\n", $2 / ($1 > 0 ? $1 : 1), $0 }' "$table" | sort -rn | head -n "$top" | sed 's/^/    /'
echo "  by peak:"
sort -k2,2 -rn "$table" | head -n "$top" | sed 's/^/    /'
echo "  by total per input byte:"
awk '{ printf "%.1f %s\n", $3 / ($1 > 0 ? $1 : 1), $0 }' "$table" | sort -rn | head -n "$top" | sed 's/^/    /'
echo "  above the bound:"
awk '$8 == 1 { print "    " $0 }' "$table" | sort -k2,2 -rn | head -n "$top"
