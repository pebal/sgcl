#!/bin/sh
# A fuzzing campaign with libFuzzer (Homebrew's LLVM: brew install llvm) on
# one harness written to its ABI (tests/<module>/fuzz/<name>_fuzz.cpp),
# under ASan and UBSan:
#
#   tests/fuzz/run.sh tests/net/http/fuzz/http_head_fuzz.cpp 600 [libFuzzer options...]
#
# The corpus grows in build-fuzz/corpus/<name>/ (outside the repository),
# started from the harness's seeds (a seeds/<name>/ directory beside it);
# a crash is written to build-fuzz/crash/<name>/, to be kept as a
# regression file beside the seeds. The dictionary is tests/fuzz/dict/<name>.dict
# when there is one. <name> is the file's name without _fuzz.cpp: lower-case
# letters, digits and _ alone, and the harness's own across the tree; a
# harness that is not there, a name of other characters and a name another
# <name>_fuzz.cpp of tests/ (its seeds/ directories aside) or
# tests/fuzz/<name>.cpp gives too stop run.sh before anything is made (below,
# DESIGN 1616). The collector's own heap is not LSan's to judge
# (-detect_leaks=0), and -fork re-executes the binary rather than
# forking a process whose collector has threads.
#
# The memory mode is on (DESIGN 556, 558; tests/fuzz/memory.cpp): every
# input's peak memory, unmanaged (ASan's malloc hooks: the blocks the input
# allocated and holds, whatever earlier inputs left and it frees) and
# managed (the engine's Debug counter), is held to a bound, and an input above it aborts
# with the numbers, saved to build-fuzz/crash/<name>/ like any crash. The
# bound is the harness's row of tests/fuzz/memory_bounds.txt: a parser's is
# 64 x the input's size + 1 MB (also every harness not listed); a decoder's
# is per byte of the input and of what the library produced, which the
# harness reports, and its total is bounded too. A harness keeps reference
# libraries and buffers of its own out of the count (tests/fuzz/memory.h:
# sgcl_fuzz::output, sgcl_fuzz::unmetered). SGCL_FUZZ_MEMORY_UNIT, _RATIO,
# _TOTAL_RATIO and _SLACK (K, M, G) override the row; SGCL_FUZZ_MEMORY=0
# turns the check off, for diagnosis only. The harness is compiled with its
# LLVMFuzzerTestOneInput renamed and memory.cpp's wraps it.
# SGCL_FUZZ_BUILD_ONLY=1 builds build-fuzz/bin/<name> and stops (memory_replay.sh).
# SGCL_FUZZ_BINARY=<path> builds nothing and runs that binary, a harness the
# build seat built and handed over (tools/build_seat.py, DESIGN 1303): the
# seeds, dictionary, memory bounds and corpus are this checkout's.
#
# SGCL_FUZZ_SANITIZER chooses the set of checks beside libFuzzer's coverage
# and ASan (whose malloc hooks the memory mode reads, so it stays in every
# set): unset or `default`, the undefined-behaviour sanitizer, as above;
# `overflow`, clang's unsigned and signed integer-overflow checks and its
# implicit integer truncation and sign-change checks in its place, the
# functions of tools/overflow_ignorelist.txt left out (its libc++ entry takes
# the Homebrew libc++ this clang compiles with as well as the SDK's), the
# first report ending the run as a crash (the preset agent-overflow's set,
# package 1272a, docs/tools/overflow_checks.md; the two lists name the same
# checks and patterns).
# Under `overflow` the library is built in build-fuzz/lib-overflow (or
# lib-<settings>-overflow), the harness as build-fuzz/bin/<name>.overflow, and
# an input that wraps is saved to build-fuzz/crash/<name>/ named overflow-*;
# the corpus is the same. `overflow-census` is the same set recoverable (the
# preset's SGCL_OVERFLOW_RECOVER=ON): each place is printed once and the run
# goes on to its end, its log read by tools/overflow_reports.py; library
# build-fuzz/lib-overflow-census, harness <name>.overflow-census. Any other
# value stops run.sh before any build.
#
# The build needs ninja on the PATH (the library is configured with Ninja,
# DESIGN 1344; without it run.sh stops before any build, saying so) and is
# incremental (DESIGN 1327): the harness's object (build-fuzz/bin/<name>.o)
# is compiled again only when the harness, a header it includes (the
# compiler's dependency file says which) or its command changed;
# memory.cpp's object is one per library and standard
# (build-fuzz/bin/memory.<library>.<standard>.o, the same for every harness
# of the set), compiled again on the same conditions; the program is linked
# again only when an object, the tables or the library changed. Each
# harness's build files and records lie in build-fuzz/ninja/.
#
# The longest input libFuzzer makes (-max_len, DESIGN 562): SGCL_FUZZ_MAX_LEN
# when set (1048576 for a run over large inputs); else libFuzzer's own
# default as it was before the large seeds: the largest seed, at least 4096
# bytes, the seeds named large-* (64 KB to 1 MB: compressible text next to
# noise, long repeats, deep nesting; tests/fuzz/large_seeds.py) left out of
# it and read only up to that length. A -max_len given on the command line
# wins over both. The corpus directory is shared by both kinds of run: after
# a SGCL_FUZZ_MAX_LEN run it holds entries up to 1 MB, and a later default
# run reads each of them cut to its seed-based length (libFuzzer truncates
# every input past -max_len as it loads it, and may keep the cut copy as a
# new entry), so only a SGCL_FUZZ_MAX_LEN run exercises them whole.
set -e
src=$1
seconds=${2:-60}
shift 2 || shift $#
root=$(cd "$(dirname "$0")/../.." && pwd)
name=$(basename "$src" .cpp)
name=${name%_fuzz}   # tests/fuzz/timeout_check.cpp, not a harness of the library, is built alike
# One name, one harness (DESIGN 1616): the program, its object and build
# file, the corpus and the crashes are named after the name alone. So the
# harness is named by its path from the tree's root and must be there (an
# absolute or a stale path is refused as such, never taken for a second
# harness); its name is lower-case letters, digits and _ alone (the volume may
# fold case, so Graph and graph would be one program, and a dot would meet
# the sets' programs, <name>.overflow); and a harness whose name another
# source of the tree would be built under (a <name>_fuzz.cpp anywhere under
# tests/ but its seeds/ directories, compared without case, or
# tests/fuzz/<name>.cpp, the runner's
# own programs built alike) is refused, naming both. All of it before any
# directory, lock or compiler, in every form of a run, status 2. The search
# is one walk of tests/ by find, the seeds/ directories left out (inputs,
# never sources, and most of the files): 14 to 16 ms more of the runner's
# time to its program's start, 53 to 54 ms against 38 to 39 (two series on
# the tree of 2026-12-02, 338 harnesses: about 5 s over a run of all).
if [ ! -f "$root/$src" ]; then
    echo "run.sh: $src: no such file in $root (a harness is named by its path from the tree's root)" >&2
    exit 2
fi
case "$name" in
    ''|*[!abcdefghijklmnopqrstuvwxyz0123456789_]*)   # spelled out: a range may take capitals in a locale's collation
        echo "run.sh: $src: the name '$name' is not of lower-case letters, digits and _ alone: the volume may fold case and a dot meets the programs of a set (<name>.overflow); rename the harness and its seeds' directory (DESIGN 1616)" >&2
        exit 2 ;;
esac
found=$(find "$root/tests" -name seeds -prune -o -iname "${name}_fuzz.cpp" -type f -print)   # -iname: the volume may fold case
while IFS= read -r other; do
    if [ -f "$other" ] && [ ! "$other" -ef "$root/$src" ]; then
        echo "run.sh: $src and ${other#"$root"/} are both built as build-fuzz/bin/$name (its corpus build-fuzz/corpus/$name, its crashes build-fuzz/crash/$name): rename one of them, its seeds' directory seeds/<name> with it, so that every harness has a name of its own (DESIGN 1616)" >&2
        exit 2
    fi
done <<EOF
$found
$root/tests/fuzz/$name.cpp
EOF
llvm=${SGCL_LLVM:-/opt/homebrew/opt/llvm}
out=$root/build-fuzz
mkdir -p "$out/bin" "$out/corpus/$name" "$out/crash/$name"
# compiled and linked in two steps: in one, clang runs dsymutil over the
# -g binary, which grew past 40 GB on the LZMA harness; the libraries the
# harness's oracle needs (include paths and libraries, read from its
# includes by libs.sh, SGCL_FUZZ_LIBS added to them) go to both, the half
# each does not use ignored
# The harness's standard: SGCL_FUZZ_STD, else the harness's line
# `// fuzz std: c++23`, else c++20 (the library is always built in its own
# C++20): c++23 for a differential harness whose oracle is the standard
# library's C++23 (tests/core/fuzz/ranges_fuzz.cpp: Homebrew's libc++ 23,
# DESIGN 528)
fuzz_std=${SGCL_FUZZ_STD:-$(sed -n 's|^// fuzz std:[[:space:]]*\([^[:space:]]*\).*|\1|p' "$root/$src" | head -1)}
# -Werror=return-type as in every target of the tree (CMakeLists.txt, package
# 1437): a function that falls off its end without a value stops the build
# The checks beside ASan (SGCL_FUZZ_SANITIZER, above): the harness's,
# memory.cpp's and the library's compiles take the same set
case "${SGCL_FUZZ_SANITIZER:-default}" in
    default)
        checks=",undefined -fno-sanitize-recover=undefined"   # the words of before, so no object is compiled again
        set_suffix=
        artifact_tag= ;;
    overflow)
        overflow_checks=unsigned-integer-overflow,signed-integer-overflow,implicit-integer-truncation,implicit-integer-sign-change
        checks=",$overflow_checks -fno-sanitize-recover=$overflow_checks -fsanitize-ignorelist=$root/tools/overflow_ignorelist.txt -fsanitize-undefined-ignore-overflow-pattern=add-unsigned-overflow-test,negated-unsigned-const"
        set_suffix=-overflow
        artifact_tag=overflow- ;;
    overflow-census)
        overflow_checks=unsigned-integer-overflow,signed-integer-overflow,implicit-integer-truncation,implicit-integer-sign-change
        checks=",$overflow_checks -fsanitize-recover=$overflow_checks -fsanitize-ignorelist=$root/tools/overflow_ignorelist.txt -fsanitize-undefined-ignore-overflow-pattern=add-unsigned-overflow-test,negated-unsigned-const"
        set_suffix=-overflow-census
        artifact_tag=overflow-census- ;;
    *)
        echo "run.sh: SGCL_FUZZ_SANITIZER='$SGCL_FUZZ_SANITIZER' is neither 'default', 'overflow' nor 'overflow-census'" >&2
        exit 2 ;;
esac
program=$name${set_suffix:+.${set_suffix#-}}
flags="-std=${fuzz_std:-c++20} -O1 -g -fsanitize=fuzzer,address$checks -fsanitize-address-use-after-return=never -Qunused-arguments -Werror=return-type"
# the library (DESIGN 570), built as the harness is (this clang, the
# sanitizers, libFuzzer's coverage: fuzzer-no-link) by CMake in
# build-fuzz/lib, brought up to date before every build of a harness; the
# command in SGCL_BUILD_WRAPPER, when set, runs the build (a build slot),
# with the parallelism SGCL_FUZZ_BUILD_JOBS gives (3 when unset).
# One build at a time: a lock directory beside it, waited for at most 30 min.
# A harness that needs settings of the library's build (DESIGN 573: a -D of
# the harness reaches nothing of the library) names them on a line
# `// fuzz library: NAME=VALUE;...`, and gets a library of its own built
# with them, in build-fuzz/lib-<the settings>. The harness and memory.cpp
# are compiled with them too (-D each): those a header reads (the link-time
# tag's, SGCL_SIMULATION among them) must match the library's, and a
# setting of the library's alone is read by no header.
# libFuzzer's -timeout per input is 5 s; a harness whose input may
# rightly take longer (a whole server exchange per input, whose own
# deadline reports a hang first) names its own on a line
# `// fuzz timeout: SECONDS`, with the reason beside it. SECONDS is a whole
# number of at least 1: 0 would turn libFuzzer's timeout off (a hung input
# never reported) and anything else is refused, not read as the default.
input_timeout=5
if grep -q '^// fuzz timeout:' "$root/$src"; then
    input_timeout=$(sed -n 's|^// fuzz timeout:[[:space:]]*\([^[:space:]]*\).*|\1|p' "$root/$src" | head -1)
    case "$input_timeout" in
        ''|*[!0-9]*) bad=1 ;;
        *) bad=$([ "$input_timeout" -ge 1 ] && echo 0 || echo 1) ;;
    esac
    if [ "$bad" = 1 ]; then
        echo "run.sh: $src: '// fuzz timeout: $input_timeout' is not a whole number of seconds of at least 1 (0 turns libFuzzer's timeout off)" >&2
        exit 2
    fi
fi
lib=$out/lib$set_suffix
lib_definitions=$(sed -n 's|^// fuzz library: *||p' "$root/$src" | head -1)
harness_definitions=""
if [ -n "$lib_definitions" ]; then
    lib=$out/lib-$(printf '%s' "$lib_definitions" | tr -c 'A-Za-z0-9' '_')$set_suffix
    harness_definitions=$(printf '%s' "$lib_definitions" | tr ';' '\n' | sed -n 's|^ *\([A-Za-z_][A-Za-z0-9_]*=[^ ]*\) *$|-D\1|p' | tr '\n' ' ')
fi
if [ -z "${SGCL_FUZZ_BINARY:-}" ]; then
cxx=$llvm/bin/clang++
# The libraries the harness's oracle needs, read from its includes and the
# tests/ headers they include (tests/fuzz/libs.sh: <openssl/...>, <zstd.h>,
# ...), SGCL_FUZZ_LIBS added to them when set: a caller sets nothing for an
# oracle the harness includes, and every caller builds the harness with one
# command (DESIGN 1327)
. "$root/tests/fuzz/libs.sh"
fuzz_libs=$(sgcl_fuzz_libs "$root/$src")
# memory.cpp's object, one per library and standard: its command is the same
# for every harness of the set (the flags, the library's settings, the tree)
memory_object=$out/bin/memory.$(basename "$lib").${fuzz_std:-c++20}.o
# the system frameworks the library links on macOS (TLS roots and the
# Keychain: Security, CoreFoundation; io::watch: CoreServices; io's trash
# and system version: Foundation; codec:
# ImageIO, CoreGraphics; Accelerate), unused ones dropped by the linker
syslibs=""
if [ "$(uname)" = Darwin ]; then
    syslibs="-framework Security -framework CoreFoundation -framework CoreServices -framework ImageIO -framework CoreGraphics -framework Accelerate -framework Foundation"
fi
# The build files of ninja (DESIGN 1327): a word of a command quoted for the
# shell, a path of a build line escaped, a string of flags (split by the
# shell, as the commands below split it) with only its $ doubled
ninja_word() { printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")" | sed 's/\$/$$/g'; }
ninja_path() { printf '%s' "$1" | sed 's/\$/$$/g; s/ /$ /g; s/:/$:/g'; }
ninja_flags() { printf '%s' "$1" | sed 's/\$/$$/g'; }
# ninja_rules <builddir>: the head of a build file; a compile records its
# headers in the compiler's dependency file, which ninja keeps in its log
ninja_rules() {
    printf 'ninja_required_version = 1.10\nbuilddir = %s\n' "$(ninja_path "$1")"
    printf 'rule cxx\n  command = $cmd -MD -MF $out.d -c $in -o $out\n  depfile = $out.d\n  deps = gcc\n  description = compile $out\n'
    printf 'rule link\n  command = $cmd $in $libs -o $out\n  description = link $out\n'
}
command -v ninja > /dev/null 2>&1 || { echo "run.sh: ninja is not on the PATH: the fuzz library is configured with Ninja and the harness built by it (DESIGN 1327, 1344)" >&2; exit 2; }
mkdir -p "$out/ninja"
until mkdir "$lib.lock" 2>/dev/null; do
    waited=$(( ${waited:-0} + 5 ))
    [ "$waited" -gt 1800 ] && { echo "run.sh: $lib.lock held for 30 min" >&2; exit 2; }
    sleep 5
done
trap 'rmdir "$lib.lock" 2>/dev/null' EXIT
# The library is configured with Ninja (DESIGN 1344): a source added to or
# removed from the library then compiles only that source, where a Makefile
# build compiles the whole library again. A directory an earlier run
# configured with another generator (CMake refuses to change it) is
# configured again with --fresh, said in one line: its library is built
# whole once.
fresh=
if [ -f "$lib/CMakeCache.txt" ]; then
    generator=$(sed -n 's/^CMAKE_GENERATOR:INTERNAL=//p' "$lib/CMakeCache.txt")
    if [ "$generator" != Ninja ]; then
        echo "run.sh: $lib was configured with ${generator:-an unknown generator}: configured again with Ninja (--fresh), its library built whole once" >&2
        fresh=--fresh
    fi
fi
if [ -n "$fresh" ] || [ ! -f "$lib/CMakeCache.txt" ]; then
    cmake -S "$root" -B "$lib" -G Ninja $fresh -DCMAKE_BUILD_TYPE= -DCMAKE_CXX_COMPILER="$llvm/bin/clang++" -DSGCL_CCACHE=OFF \
        -DCMAKE_CXX_FLAGS="-O1 -g -fsanitize=fuzzer-no-link,address$checks -fsanitize-address-use-after-return=never" \
        -DSGCL_BUILD_TESTS=OFF -DSGCL_BUILD_BENCHMARKS=OFF -DSGCL_DEFINITIONS="$lib_definitions" > "$lib.configure.log" 2>&1 || { cat "$lib.configure.log" >&2; exit 2; }
fi
${SGCL_BUILD_WRAPPER:-} cmake --build "$lib" -j "${SGCL_FUZZ_BUILD_JOBS:-3}" --target sgcl sgcl_tables > "$lib.build.log" 2>&1 || { tail -50 "$lib.build.log" >&2; exit 2; }
# memory.cpp, under the library's lock: one run.sh at a time writes the set's object
memory_ninja=$out/ninja/$(basename "$memory_object" .o)
{
    ninja_rules "$memory_ninja"
    printf 'build %s: cxx %s\n' "$(ninja_path "$memory_object")" "$(ninja_path "$root/tests/fuzz/memory.cpp")"
    printf '  cmd = %s %s -I%s\n' "$(ninja_word "$cxx")" "$(ninja_flags "$flags $harness_definitions")" "$(ninja_word "$root")"
} > "$memory_ninja.ninja"
ninja -f "$memory_ninja.ninja" "$memory_object"
rmdir "$lib.lock"
trap - EXIT
# the archive of the optional headers' units (DESIGN 931: the tables of
# sgcl/txt/dictionaries/, encodings/, collation/ and the tz database of
# sgcl/time/tzdata.h), before the library, whose functions its units call
tables=""
[ -f "$lib/libsgcl_tables.a" ] && tables="$lib/libsgcl_tables.a"
harness_ninja=$out/ninja/$program
{
    ninja_rules "$harness_ninja"
    printf 'build %s: cxx %s\n' "$(ninja_path "$out/bin/$program.o")" "$(ninja_path "$root/$src")"
    printf '  cmd = %s %s -I%s %s -DLLVMFuzzerTestOneInput=sgcl_fuzz_harness_one_input\n' "$(ninja_word "$cxx")" \
        "$(ninja_flags "$flags $harness_definitions")" "$(ninja_word "$root")" "$(ninja_flags "$fuzz_libs")"
    printf 'build %s: link %s %s | %s %s\n' "$(ninja_path "$out/bin/$program")" "$(ninja_path "$out/bin/$program.o")" \
        "$(ninja_path "$memory_object")" "$( [ -n "$tables" ] && ninja_path "$tables")" "$(ninja_path "$lib/libsgcl.a")"
    printf '  cmd = %s %s\n' "$(ninja_word "$cxx")" "$(ninja_flags "$flags")"
    printf '  libs = %s %s %s %s\n' "$( [ -n "$tables" ] && ninja_word "$tables")" "$(ninja_word "$lib/libsgcl.a")" \
        "$(ninja_flags "$fuzz_libs")" "$syslibs"
} > "$harness_ninja.ninja"
ninja -f "$harness_ninja.ninja" "$out/bin/$program"
[ "${SGCL_FUZZ_BUILD_ONLY:-0}" = 1 ] && exit 0
fi
. "$root/tests/fuzz/libs.sh"
sgcl_fuzz_memory_bounds "$root" "$src"
seeds=$(dirname "$root/$src")/seeds/$name
dict=$root/tests/fuzz/dict/$name.dict
max_len=${SGCL_FUZZ_MAX_LEN:-}
if [ -z "$max_len" ]; then
    max_len=4096
    if [ -d "$seeds" ]; then
        largest=$(find "$seeds" -type f ! -name 'large-*' -exec wc -c {} + | awk '$2 != "total" && $1 > m { m = $1 } END { print m + 0 }')
        [ "$largest" -gt "$max_len" ] && max_len=$largest
        [ "$max_len" -gt 1048576 ] && max_len=1048576
    fi
fi
set -- -max_total_time="$seconds" -timeout="$input_timeout" -rss_limit_mb=4096 -detect_leaks=0 -use_value_profile=1 -print_funcs=0 \
    -artifact_prefix="$out/crash/$name/$artifact_tag" -print_final_stats=1 -max_len="$max_len" "$@"
[ -f "$dict" ] && set -- -dict="$dict" "$@"
exec "${SGCL_FUZZ_BINARY:-$out/bin/$program}" "$@" "$out/corpus/$name" $( [ -d "$seeds" ] && echo "$seeds" )
