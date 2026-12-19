#!/bin/zsh
# The same measurements in every environment, the best of RUNS=3 runs:
# SGCL and classic C++ (this tree, optimized build), Go (benchmarks/go, at
# its default GOGC=100) and Java with ZGC (benchmarks/java). Every run is one process
# under /usr/bin/time for the peak resident size, printed last on every line as rss=<MB>
# (DESIGN 558). Prints one line per run:
# fields separated by `|`, the first the case, the last the numbers of
# that case. Java runs under a heap ceiling (-Xmx) of about twice SGCL's
# peak memory in the same case: with the default ceiling (a quarter of
# the machine) ZGC hardly collects in runs this short. VARIANTS="java-zgc"
# (or any list of variants) reruns those only; CASES="alloc copy" (or any
# list of cases) runs those only. Every run goes under a time cap of CAP=300
# seconds (DESIGN 808): a run that does not end within it is ended and
# printed as "TIMEOUT|<command>|cap=<s>s|rss=<MB>MB"; a benchmark that
# waits for an event and passes its own deadline (bench::Deadline, 240 s)
# ends with status 124 and is printed as "TIMEOUT|<command>|deadline|...";
# one that ends with another status other than 0 as
# "FAILED|<command>|status=<n>|rss=<MB>MB"; such a case is not run
# again; the case's own line follows, with what an earlier run that
# ended well printed, else what this one printed.
#   benchmarks/compare.sh [build-dir=build-release] [java=/opt/homebrew/opt/openjdk/bin]
set -e
BIN=${1:-build-release}/benchmarks
JBIN=${2:-/opt/homebrew/opt/openjdk/bin}
T=$(mktemp -d)
# every Go benchmark but codec, ssh, ocsp and acme, which are modules of their own (golang.org/x/image,
# built by benchmarks/codec/run.sh; golang.org/x/crypto, built by the ssh and acme cases and for CASES=net below): in
# ./... their imports stopped the whole build
(cd benchmarks/go && go build -o "$T/" $(ls -d */(N) | grep -v -e '^codec/$' -e '^ssh/$' -e '^ocsp/$' -e '^acme/$' | sed 's|^|./|'))
"$JBIN/javac" -d "$T/jout" benchmarks/java/*.java(N)
# OnSpinWaitInst=isb: Thread.onSpinWait as the pause instruction (HotSpot's
# default on arm64 is yield, a no-op on Apple silicon), for the backoff of
# the lock-free stack; harmless where nothing spins
JAVA=("$JBIN/java" -XX:+UseZGC -XX:+UnlockDiagnosticVMOptions -XX:OnSpinWaitInst=isb -Duser.language=en -Duser.country=US -cp "$T/jout")
CORES=$(getconf _NPROCESSORS_ONLN)
VARIANTS=${VARIANTS:-sgcl unique shared std go java-zgc python}
CASES=${CASES:-alloc alloc_slots copy atomic weak expiry stack queue cstack cmap umap uiter set flat cow chan bqueue pqueue intern wmap wchurn wclear weakmap spsc build cache counter sketch im bcast async coordination many delay io snapshot math net net_more imap netmem pop3 mqtt ldap amqp nats jsonrpc ntp webdav s3 ssh sftp mail acme jose hpke mldsa slhdsa pkcs12 cms hash crypto compress json xml compound_file asn1 uuid mime plist protobuf avro describe value_ops simnet grpc cbor yaml toml config calendar json_schema time txt slog bt graph lt string}
want() { [[ " $VARIANTS " == *" $1 "* ]]; }
want_im() { case "$1" in sgcl|std) want "$1";; *) probe "$BIN/bench_immutable" vector "$1" 1;; esac; }   # an immer variant when the binary has it (-DSGCL_IMMER_INCLUDE)
case_() { [[ " $CASES " == *" $1 "* ]]; }

RUNS=${RUNS:-3}
CAP=${CAP:-300}   # seconds a run may take (DESIGN 808)
exec 9>&1         # the script's output, for capped's TIMEOUT line of a command whose output goes to a file
# The command in a process group of its own under perl, which waits for it and passes its status on; past CAP
# seconds (or on an interrupt) the whole group is killed, the servers or clients a driver started with it, and
# the status is 142 (130). /usr/bin/time around it sees the command's peak resident size: a process's usage as
# wait4 gives it includes its children's that it waited for.
CAPPED=(perl -e 'my $c = shift; my $p = fork() // die "fork: $!"; if (!$p) { setpgrp(0, 0); exec @ARGV or exit 127 } my $end = sub { kill "KILL", -$p; waitpid($p, 0); exit $_[0] }; $SIG{ALRM} = sub { $end->(142) }; $SIG{INT} = $SIG{TERM} = sub { $end->(130) }; alarm $c; waitpid($p, 0); exit($? & 127 ? 128 + ($? & 127) : $? >> 8)' "$CAP")
field() { echo "$OUT" | tr ' ' '\n' | grep "^$1=" | tail -1 | cut -d= -f2 | tr -d 's'; }
run1() {   # run1 cmd... -> sets OUT (stdout), RSS (MB) and STATUS; a TIMEOUT or FAILED line for a run that did not end well
    STATUS=0
    /usr/bin/time -l "${CAPPED[@]}" "$@" >"$T/out" 2>"$T/time" || STATUS=$?
    OUT=$(cat "$T/out"); RSS=$(grep 'maximum resident' "$T/time" | awk '{printf "%.0f", $1/1048576}')
    case $STATUS in
        0) ;;
        142) echo "TIMEOUT|$*|cap=${CAP}s|rss=${RSS}MB";;
        124) echo "TIMEOUT|$*|deadline|rss=${RSS}MB";;   # bench::Deadline: the program's own end of a wait
        *) echo "FAILED|$*|status=$STATUS|rss=${RSS}MB";;
    esac
}
capped() {   # capped cmd...: a command outside run (a driver, data made for a case) under the cap; one that does not end is a TIMEOUT line and the series goes on, any other status is the command's
    local rc=0
    /usr/bin/time -l -o "$T/ctime" "${CAPPED[@]}" "$@" || rc=$?
    [ $rc = 142 ] && { echo "TIMEOUT|$*|cap=${CAP}s|rss=$(grep 'maximum resident' "$T/ctime" | awk '{printf "%.0f", $1/1048576}')MB" >&9; return 0; }   # to the script's output, past the command's redirection
    return $rc
}
probe() {   # probe cmd...: 0 when an optional variant runs; one that does not end is a TIMEOUT line and counts as absent (DESIGN 808)
    local rc=0
    "${CAPPED[@]}" "$@" > /dev/null 2>&1 || rc=$?
    [ $rc = 142 ] && echo "TIMEOUT|$*|cap=${CAP}s|probe" >&9
    return $rc
}
KEY=wall   # the field the best of RUNS is chosen by (the run's other numbers come with it)
higher() { [ "$KEY" = ops/s ] || [ "$KEY" = MB/s ]; }   # the keys where more is better
run() {    # run cmd... -> OUT and RSS of the best of RUNS runs: the lowest KEY, or the highest when KEY is ops/s or MB/s
    local best="" bout brss
    for i in $(seq 1 $RUNS); do
        run1 "$@"
        if [ $STATUS != 0 ]; then   # no end or a failure: not run again, the line of a run that ended well if one did
            [ -z "$best" ] && { bout=$OUT; brss=$RSS; }
            break
        fi
        local v=$(field $KEY)
        if [ -z "$best" ] || { higher && [ "$(echo "$v > $best" | bc)" = 1 ]; } || { ! higher && [ "$(echo "$v < $best" | bc)" = 1 ]; }; then
            best=$v; bout=$OUT; brss=$RSS
        fi
    done
    OUT=$bout; RSS=$brss
}

if case_ alloc; then
KEY=ns/alloc
echo "# allocation: alloc|size|threads|variant|ns per alloc|cpu s"
for s in 32 256; do for t in 1 4 $CORES; do
    for v in sgcl unique shared; do want $v && { run "$BIN/bench_allocation" $v $t $s; echo "alloc|$s|$t|$v|$(field ns/alloc)|$(field cpu)|rss=${RSS}MB"; }; done
    want go && { run "$T/allocation" $t $s; echo "alloc|$s|$t|go|$(field ns/alloc)|$(field cpu)|rss=${RSS}MB"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx256m Allocation $t $s; echo "alloc|$s|$t|java-zgc|$(field ns/alloc)|$(field cpu)|rss=${RSS}MB"; }
done; done
fi

if case_ alloc_slots; then
KEY=ns/alloc
echo "# allocation into 1024 slots per thread, each thread filling its array of slots in index order and emptying it again: alloc_slots|size|threads|slots|variant|ns per alloc and free|ns per alloc in the fill loops|cpu s"
for s in 32 256; do for t in 1 4 $CORES; do
    n=1024
    gn=$(( s == 256 ? 5000000 : 20000000 ))   # objects per thread for Go and Java, the count bench_allocation makes of 20000000 (a quarter for 256 B)
    for v in sgcl unique shared; do want $v && { run "$BIN/bench_allocation" $v $t $s 20000000 $n; echo "alloc_slots|$s|$t|$n|$v|$(field ns/alloc)|$(field fill_ns)|$(field cpu)|rss=${RSS}MB"; }; done
    want go && { run "$T/allocation" $t $s $gn $n; echo "alloc_slots|$s|$t|$n|go|$(field ns/alloc)|$(field fill_ns)|$(field cpu)|rss=${RSS}MB"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx256m Allocation $t $s $gn $n; echo "alloc_slots|$s|$t|$n|java-zgc|$(field ns/alloc)|$(field fill_ns)|$(field cpu)|rss=${RSS}MB"; }
done; done
fi

if case_ copy; then
KEY=ns/copy
echo "# pointer copy, 50 M per thread: copy|threads|mode|variant|ns per copy (mode stack: a local; heap: a field; 4 threads share the target)"
for t in 1 4; do for m in stack heap; do
    extra=""; [ $t != 1 ] && extra=shared
    for v in sgcl unique shared; do want $v && { run "$BIN/bench_write_barrier" $v $t $m 1 $extra; echo "copy|$t|$m|$v|$(field ns/copy)|rss=${RSS}MB"; }; done
    want go && { run "$T/write_barrier" $t $m 1 $extra; echo "copy|$t|$m|go|$(field ns/copy)|rss=${RSS}MB"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx256m WriteBarrier $t $m 1 $extra; echo "copy|$t|$m|java-zgc|$(field ns/copy)|rss=${RSS}MB"; }
done; done
fi

if case_ atomic; then
KEY=ns/op
echo "# atomic pointer, the operations that store a value (DESIGN 1137), 100 M per thread (store_new, plain_new: a new object each, 20 M; mixed: 3 M per thread at 64 shared words with full collections meanwhile): atomic|op|threads|variant|ns per op|cpu s (sgcl's ref_store and handle_store have no Go twin)"
for op in store ref_store exchange cas_ok cas_fail handle_store assign load; do
    want sgcl && { run "$BIN/bench_atomic" sgcl $op 1 100000000; echo "atomic|$op|1|sgcl|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
    case $op in ref_store|handle_store) ;; *) want go && { run "$T/atomic" $op 1 100000000; echo "atomic|$op|1|go|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; };; esac
done
for op in store_new plain_new; do
    want sgcl && { run "$BIN/bench_atomic" sgcl $op 1 20000000; echo "atomic|$op|1|sgcl|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
    want go && { run "$T/atomic" $op 1 20000000; echo "atomic|$op|1|go|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
done
for t in $CORES 32; do
    want sgcl && { run "$BIN/bench_atomic" sgcl mixed $t 3000000; echo "atomic|mixed|$t|sgcl|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
    want go && { run "$T/atomic" mixed $t 3000000; echo "atomic|mixed|$t|go|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
done
fi

if case_ weak; then
KEY=ns/op
echo "# weak pointer, 20 M per thread: weak|op|threads|variant|ns per op (churn: a new object and a weak pointer to it; make_old: a weak pointer to each of 262 144 objects made before two collections, the rounds alone timed; Java has neither)"
for op in lock expired copy make churn make_old lock_old; do for t in 1 4; do
    for v in sgcl shared; do want $v && { run "$BIN/bench_weak_ptr" $v $t $op; echo "weak|$op|$t|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want go && { run "$T/weak_ptr" $t $op; echo "weak|$op|$t|go|$(field ns/op)|rss=${RSS}MB"; }
    [ "$op" != churn ] && [ "$op" != make_old ] && [ "$op" != lock_old ] && want java-zgc && { run "${JAVA[@]}" -Xmx256m WeakPtr $t $op; echo "weak|$op|$t|java-zgc|$(field ns/op)|rss=${RSS}MB"; }
done; done
echo "# weak pointers in a collection (DESIGN 1194, 1277): weak|op|1|variant|ns per forced full collection (collect_live, collect_dying: 10^6 weak pointers to live or dying objects; collect_dying4: four each to 250 000 dying; collect_small: 1000)"
for op in collect_live collect_dying collect_dying4 collect_small; do
    want sgcl && { run "$BIN/bench_weak_ptr" sgcl 1 $op; echo "weak|$op|1|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/weak_ptr" 1 $op; echo "weak|$op|1|go|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# a lookup of a weak map (DESIGN 1277): weak|op|1|variant|ns per lookup (find: 1000 live keys; find_large: 100 000; Go: a map keyed by weak.Pointer)"
for op in find find_large; do
    want sgcl && { run "$BIN/bench_weak_ptr" sgcl 1 $op; echo "weak|$op|1|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/weak_ptr" 1 $op; echo "weak|$op|1|go|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# locks while full collections run back to back: weak|op|threads|variant|ns per lock|collections meanwhile (lock_one: one object; lock_line: an object a thread, their states on one line)"
for op in lock_one lock_line; do for t in $CORES 32; do
    want sgcl && { run "$BIN/bench_weak_ptr" sgcl $t $op; echo "weak|$op|$t|sgcl|$(field ns/op)|$(field cycles)|rss=${RSS}MB"; }
    want go && { run "$T/weak_ptr" $t $op; echo "weak|$op|$t|go|$(field ns/op)|$(field cycles)|rss=${RSS}MB"; }
done; done
echo "# a collection while threads lock objects only weak pointers hold (DESIGN 1194, 1277): weak|op|threads|interval|variant|ns per forced full collection|objects it found unreachable (collect_locked: 80 000 objects; collect_locked4: 320 000; interval: empty loop steps between a thread's locks)"
for op in collect_locked collect_locked4; do for t in 8 $CORES; do for i in 100 20000; do
    want sgcl && { run "$BIN/bench_weak_ptr" sgcl $t $op $i; echo "weak|$op|$t|$i|sgcl|$(field ns/op)|$(field died)|rss=${RSS}MB"; }
    want go && { run "$T/weak_ptr" $t $op $i; echo "weak|$op|$t|$i|go|$(field ns/op)|$(field died)|rss=${RSS}MB"; }
done; done; done
fi
if case_ expiry; then
KEY=ns/op
echo "# an expiry_queue and weak pointers as keys, n = 10^6 (DESIGN 1381, 1410): expiry|op|variant|ns per op (watch: an object watched, a node made; idle_drain: a drain that finds nothing, per watched object; expire: dropped and handed out, per object; take: the drain alone after the collection, per object; map_erase: SGCL the drain erasing a weak_map's keys, Go the collection and the cleanups; walk: a full collection while every object is watched, per object; collect_live: the same unwatched; collect_weak: dropped objects with a weak pointer each, one collection; threads: more threads than cores watching and dropping, one reading, until all are handed out, per object; map_sweep: a weak_map's sweep per entry; key_*: a lookup in a map keyed by tracked_ptr or by weak pointers)"
for op in watch idle_drain expire take map_erase walk collect_live collect_weak threads map_sweep key_tracked key_weak key_weak_other; do
    want sgcl && { run "$BIN/bench_expiry_queue" $op; echo "expiry|$op|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    case $op in idle_drain|take|map_sweep) ;; *) want go && { run "$T/expiry_queue" $op; echo "expiry|$op|go|$(field ns/op)|rss=${RSS}MB"; };; esac
done
fi

if case_ weakmap; then
KEY=ns/op
echo "# a weak_map, the dead entries erased through an expiry queue of its own (DESIGN 1411): weakmap|op|n|variant|ns per op (insert, find: per call; erase_insert: an erase and an insertion of a live key; churn: a step of a window of n live keys, held= the most entries held; bytes: bytes an entry; cycle: a full collection beside n live entries on the collector's thread alone (Go: its own collector, all its threads), ns; purge: per dead entry, the calls after one collection; sweep: per dead entry; sweep_few: the same with 100 live entries a dead one. Go: a map keyed by weak.Pointer with runtime.AddCleanup, at most 8 dead keys erased a call)"
for c in "insert 10000" "insert 1000000" "find 10000" "find 1000000" "erase_insert 10000" "erase_insert 1000000" "churn 1000" "churn 10000" "churn 100000" "bytes 1000000" "cycle 1000000" "purge 1000000" "sweep 1000000" "sweep_few 1000000"; do
    set -- $c
    want sgcl && { run "$BIN/bench_weak_map" $1 $2; echo "weakmap|$1|$2|sgcl|$(field ns/op)|held=$(field held)|rss=${RSS}MB"; }
    want go && { run "$T/weak_map" $1 $2; echo "weakmap|$1|$2|go|$(field ns/op)|held=$(field held)|rss=${RSS}MB"; }
done
fi

if case_ snapshot; then
KEY=ns/op
echo "# heap snapshot of a tree of 1 M objects: snapshot|op|variant|ns per object|bytes (sgcl: collector::write_heap_snapshot to a file, heap_snapshot to a string, Chrome DevTools' JSON; go: runtime/debug.WriteHeapDump, Go's own binary dump, for orientation)"
for op in file string; do want sgcl && { run "$BIN/bench_heap_snapshot" sgcl 1000000 $op; echo "snapshot|$op|sgcl|$(field ns/object)|$(field bytes)|rss=${RSS}MB"; }; done
want go && { run "$T/heap_snapshot" 1000000; echo "snapshot|dump|go|$(field ns/object)|$(field bytes)|rss=${RSS}MB"; }
fi

if case_ string; then
KEY=ns/op
echo "# string, 2 M in nodes: string|op|len|variant|ns per op"
for op in make copy hash1 hashn; do for len in 10 100; do
    for v in sgcl std; do want $v && { run "$BIN/bench_string" $v $op $len; echo "string|$op|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want go && { run "$T/string" $op $len; echo "string|$op|$len|go|$(field ns/op)|rss=${RSS}MB"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx2g Strings $op $len; echo "string|$op|$len|java-zgc|$(field ns/op)|rss=${RSS}MB"; }
done; done
for op in substr trim; do for len in 10 100; do   # a piece kept: no Java case
    for v in sgcl std; do want $v && { run "$BIN/bench_string" $v $op $len; echo "string|$op|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want go && { run "$T/string" $op $len; echo "string|$op|$len|go|$(field ns/op)|rss=${RSS}MB"; }
done; done
for len in 10 70000 1000000; do   # the whole of a string as a string (DESIGN 679): no Java case
    for v in sgcl std; do want $v && { run "$BIN/bench_string" $v whole $len; echo "string|whole|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want go && { run "$T/string" whole $len; echo "string|whole|$len|go|$(field ns/op)|rss=${RSS}MB"; }
done
for op in build_char build_piece; do for len in 16 1024 65536; do   # a string built of characters or pieces of 16 (DESIGN 893): sgcl the builder, std a std::string copied, concat string + (sgcl's variant), go strings.Builder; no Java case
    for v in sgcl std; do want $v && { run "$BIN/bench_string" $v $op $len; echo "string|$op|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want sgcl && { run "$BIN/bench_string" concat $op $len; echo "string|$op|$len|concat|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/string" $op $len; echo "string|$op|$len|go|$(field ns/op)|rss=${RSS}MB"; }
done; done
for op in plus_slice_lit plus_str_slice; do for len in 8 300; do   # a piece of len characters + ".jpg", "prefix:" + a piece (DESIGN 984): sgcl a string_slice and +, std a std::string_view appended to a reserved std::string, go a substring and +; no Java case
    for v in sgcl std; do want $v && { run "$BIN/bench_string" $v $op $len; echo "string|$op|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want go && { run "$T/string" $op $len; echo "string|$op|$len|go|$(field ns/op)|rss=${RSS}MB"; }
done; done
fi

if case_ stack; then
KEY=ns/op
echo "# lock-free stack, mixed, 1 M per thread: stack|threads|variant|ns per op (the median over 8 line offsets of the head, benchmarks/line_spread.h)"
for t in 1 4 16 32 64; do
    for v in sgcl unique shared; do want $v && { run "$BIN/bench_lockfree_stack" $v $t mixed 1000000; echo "stack|$t|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want go && { run "$T/lockfree_stack" $t mixed 1000000; echo "stack|$t|go|$(field ns/op)|rss=${RSS}MB"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx256m LockFreeStack $t mixed 1000000; echo "stack|$t|java-zgc|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ queue || case_ cstack; then
KEY=ns/op
echo "# concurrent queue and stack, mixed, 200 k per thread: conc|queue or stack|threads|variant|ns per op (stack: the median over 8 line offsets of the head, benchmarks/line_spread.h; mutex: the std container of shared_ptr under a mutex; shared: the algorithm on atomic shared_ptr)"
for c in queue stack; do
    { [ $c = queue ] && case_ queue; } || { [ $c = stack ] && case_ cstack; } || continue
    for t in 1 4 16 32 64; do
        want sgcl && { v=sgcl; run "$BIN/bench_concurrent" $c $v $t mixed 200000; echo "conc|$c|$t|$v|$(field ns/op)|rss=${RSS}MB"; }
        want shared && { for v in mutex shared; do run "$BIN/bench_concurrent" $c $v $t mixed 200000; echo "conc|$c|$t|$v|$(field ns/op)|rss=${RSS}MB"; done; }
        want go && { run "$T/concurrent" $c $t mixed 200000; echo "conc|$c|$t|go|$(field ns/op)|rss=${RSS}MB"; }
        want java-zgc && { run "${JAVA[@]}" -Xmx256m Concurrent $c $t mixed 200000; echo "conc|$c|$t|java-zgc|$(field ns/op)|rss=${RSS}MB"; }
    done
done
fi

if case_ cmap || case_ umap || case_ set; then
KEY=wall
echo "# concurrent map (a skip list), umap (a hash map) and set (a skip list), 200 k keys, 200 k operations per thread: conc|map or umap or set|threads|variant|ns per insert|ns per find|ns per mixed op|cpu s|rss MB (mutex: the std container under a mutex, rwlock: under a shared_mutex; umap in Go: sync.Map)"
mline() { echo "conc|$1|$2|$3|$(field insert)|$(field find)|$(field mixed)|$(field cpu)|$RSS|rss=${RSS}MB"; }
for c in map umap set; do
    { [ $c = map ] && case_ cmap; } || { [ $c = umap ] && case_ umap; } || { [ $c = set ] && case_ set; } || continue
    for t in 1 4 16 32 64; do
        want sgcl && { v=sgcl; run "$BIN/bench_concurrent" $c $v $t 200000 200000; mline $c $t $v; }
        want shared && { run "$BIN/bench_concurrent" $c mutex $t 200000 200000; mline $c $t mutex; run "$BIN/bench_concurrent" $c rwlock $t 200000 200000; mline $c $t rwlock; }
        want go && { run "$T/concurrent" $c $t 200000 200000; mline $c $t go; }
        want java-zgc && { run "${JAVA[@]}" -Xmx128m Concurrent $c $t 200000 200000; mline $c $t java-zgc; }
    done
done
fi

if case_ uiter; then
KEY=wall
echo "# concurrent::map after its 100 k elements are erased, one thread asking: conc|uiter|threads|variant|ns per insert|ns per erase|us the first empty()|ns per empty() after|ns per begin()|ns per churn round (insert, erase, empty) on the emptied map|ns per element iterated (refilled)|ns per element drained by erase(begin()) of 20 k|ns per element of clear() (refilled)|ns per operation of a wave (100 k in, seven eighths out, in again, four times)|ms the longest single erasure of a chain of 100 k takes (sgcl)|rss MB (Go: sync.Map, Range for the first element; it never lowers its buckets)"
uline() { local s=$(field erase_max_ms); echo "conc|uiter|$1|$2|$(field insert)|$(field erase)|$(field empty_first)|$(field empty)|$(field begin)|$(field churn)|$(field iterate)|$(field drain_per)|$(field clear)|$(field wave)|${s:--}|rss=${RSS}MB"; }
for t in 1 4; do
    want sgcl && { run "$BIN/bench_concurrent" uiter sgcl $t 100000 1000 20000; uline $t sgcl; }
    want go && { run "$T/concurrent" uiter $t 100000 1000 20000; uline $t go; }
done
fi

if case_ flat; then
KEY=ns/op
echo "# flat_map against Go's two sorted slices (slices.BinarySearch, slices.Insert), 100 k random long keys: flat|variant|ns per element built from the two vectors (sorted, duplicates dropped)|ns per find|ns per element iterated|ns per insert one at a time (20 k into an empty map)"
for v in sgcl go; do
    { [ $v = sgcl ] && want sgcl && run "$BIN/bench_flat" sgcl 100000 20000; } || { [ $v = go ] && want go && run "$T/flat" 100000 20000; } || continue
    echo "flat|$v|$(field build)|$(field find)|$(field iterate)|$(field insert)|rss=${RSS}MB"
done
fi

if case_ cow; then
KEY=ns/read
echo "# copy_on_write over 64 longs, threads - 1 readers of 2 M snapshots each, one writer: conc|cow|threads|variant|ns per read|ns per write|writes (shared: shared_ptr with the atomic operations of <memory>; rwlock: the array under a shared_mutex, changed in place)"
cline() { echo "conc|cow|$1|$2|$(field ns/read)|$(field ns/write)|$(field writes)|rss=${RSS}MB"; }
for t in 4 16 32 64; do
    want sgcl && { v=sgcl; run "$BIN/bench_concurrent" cow $v $t 2000000; cline $t $v; }
    want shared && { run "$BIN/bench_concurrent" cow shared $t 2000000; cline $t shared; run "$BIN/bench_concurrent" cow rwlock $t 2000000; cline $t rwlock; }
    want go && { run "$T/concurrent" cow $t 2000000; cline $t go; }
    want java-zgc && { run "${JAVA[@]}" -Xmx128m Concurrent cow $t 2000000; cline $t java-zgc; }
done
fi

if case_ chan; then
KEY=ns/op
echo "# channel, threads / 2 producers of 200 k items each, threads / 2 consumers: conc|chan|capacity|threads|variant|ns per item (sgcl: threads; task: sgcl::tasks on the scheduler; mutex: std::queue under a mutex with condition variables; Go: its channel, goroutines; Java: ArrayBlockingQueue, SynchronousQueue for 0)"
for cap in 0 64; do for t in 2 4 16 32 64; do
    want sgcl && { for v in sgcl task; do run "$BIN/bench_concurrent" chan $v $t $cap 200000; echo "conc|chan|$cap|$t|$v|$(field ns/op)|rss=${RSS}MB"; done; }
    want shared && { run "$BIN/bench_concurrent" chan mutex $t $cap 200000; echo "conc|chan|$cap|$t|mutex|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/concurrent" chan $t $cap 200000; echo "conc|chan|$cap|$t|go|$(field ns/op)|rss=${RSS}MB"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx128m Concurrent chan $t $cap 200000; echo "conc|chan|$cap|$t|java-zgc|$(field ns/op)|rss=${RSS}MB"; }
done; done
fi

if case_ bqueue; then
KEY=ns/op
echo "# bounded queue, threads / 2 producers of 200 k items each, threads / 2 consumers: conc|bqueue|capacity|threads|variant|ns per item (sgcl: concurrent::bounded_queue between threads; Go: its channel of the capacity, goroutines; Java: ArrayBlockingQueue)"
for cap in 64 1024; do for t in 2 4 16 32 64; do
    want sgcl && { run "$BIN/bench_concurrent" bqueue sgcl $t $cap 200000; echo "conc|bqueue|$cap|$t|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/concurrent" chan $t $cap 200000; echo "conc|bqueue|$cap|$t|go|$(field ns/op)|rss=${RSS}MB"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx128m Concurrent chan $t $cap 200000; echo "conc|bqueue|$cap|$t|java-zgc|$(field ns/op)|rss=${RSS}MB"; }
done; done
fi

if case_ pqueue; then
KEY=ns/op
echo "# priority queue, mixed, 200 k per thread, over an empty queue and over one holding 100 k: conc|pqueue|prefill|threads|variant|ns per op (sgcl: concurrent::priority_queue; mutex: std::priority_queue of shared_ptr under a std::mutex; Go: container/heap under a mutex; Java: PriorityBlockingQueue)"
for p in 0 100000; do for t in 1 4 16 32 64; do
    want sgcl && { run "$BIN/bench_concurrent" pqueue sgcl $t 200000 $p; echo "conc|pqueue|$p|$t|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want shared && { run "$BIN/bench_concurrent" pqueue mutex $t 200000 $p; echo "conc|pqueue|$p|$t|mutex|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/concurrent" pqueue $t mixed 200000 $p; echo "conc|pqueue|$p|$t|go|$(field ns/op)|rss=${RSS}MB"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx256m Concurrent pqueue $t mixed 200000 $p; echo "conc|pqueue|$p|$t|java-zgc|$(field ns/op)|rss=${RSS}MB"; }
done; done
fi

if case_ intern; then
KEY=ns/op
echo "# intern, 1000 distinct strings, 1 M per thread: conc|intern|threads|variant|ns per intern (sgcl: intern<string>::make; Go: unique.Make; Java: String.intern)"
for t in 1 4 16 32 64; do
    want sgcl && { run "$BIN/bench_concurrent" intern sgcl $t 1000 1000000; echo "conc|intern|$t|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/concurrent" intern $t 1000 1000000; echo "conc|intern|$t|go|$(field ns/op)|rss=${RSS}MB"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx128m Concurrent intern $t 1000 1000000; echo "conc|intern|$t|java-zgc|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ wmap; then
KEY=ns/op
echo "# concurrent weak map, 10 k objects, 1 M operations per thread, half insertions and half lookups: conc|wmap|threads|variant|ns per op (sgcl: concurrent::weak_map; Java: WeakHashMap under Collections.synchronizedMap; Go has none)"
for t in 1 4 16 32 64; do
    want sgcl && { run "$BIN/bench_concurrent" wmap sgcl $t 10000 1000000; echo "conc|wmap|$t|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx128m Concurrent wmap $t 10000 1000000; echo "conc|wmap|$t|java-zgc|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ wchurn; then
KEY=ns/op
echo "# concurrent weak map and set, a window of 1024 live objects a thread, 300 k steps per thread (an insertion, two lookups, an erasure by the object or through an iterator or the object left to die): conc|wmap_churn or wset_churn|threads|variant|ns per step (sgcl: concurrent::weak_map, weak_set; Go: sync.Map keyed by weak.Pointer, each object's cleanup deleting its entry, an erasure stopping it)"
for c in wmap_churn wset_churn; do
    for t in 1 4 16 32; do
        want sgcl && { run "$BIN/bench_concurrent" $c sgcl $t 1024 300000; echo "conc|$c|$t|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        want go && { run "$T/concurrent" $c $t 1024 300000; echo "conc|$c|$t|go|$(field ns/op)|rss=${RSS}MB"; }
    done
done
fi

if case_ wclear; then
KEY=ns/op
echo "# concurrent weak map, one thread: conc|wmap_clear or wmap_sweep|entries|variant|ns per entry, the best of 5 rounds (clear() of 1 M live entries, sweep() of 1 M dead ones; Go's library has no weak map with a clear or a sweep)"
for c in wmap_clear wmap_sweep; do
    want sgcl && { run "$BIN/bench_concurrent" $c sgcl 1 1000000 5; echo "conc|$c|1000000|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ spsc; then
KEY=ns/op
echo "# spsc queue, one producer of 200 k items, one consumer: conc|spsc|capacity|variant|ns per item (sgcl: spsc_queue; the bounded queue, Go and Java at two threads are in the bqueue table)"
for cap in 64 1024; do
    want sgcl && { run "$BIN/bench_concurrent" spsc sgcl 2 $cap 200000; echo "conc|spsc|$cap|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ build; then
KEY=ns/op
echo "# a structure built from a range of distinct shuffled keys on one thread: conc|build|structure|keys|variant|ns per element (no Go twin: Go has no build from a range)"
for k in smap sset umap uset; do
    want sgcl && { run "$BIN/bench_concurrent" build sgcl $k 16 1000000; echo "conc|build|$k|16|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want sgcl && { run "$BIN/bench_concurrent" build sgcl $k 200000 10; echo "conc|build|$k|200000|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ counter; then
KEY=ns/op
echo "# a count every thread adds 1 to: conc|counter|threads|variant|ns per add (sgcl: concurrent::counter, cells on lines of their own; atomic: a std::atomic<int64_t>'s fetch_add; Go: atomic.Int64's Add, Go having no striped counter)"
for t in 1 8 24; do
    want sgcl && { run "$BIN/bench_concurrent" counter sgcl $t 10000000; echo "conc|counter|$t|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want shared && { run "$BIN/bench_concurrent" counter atomic $t 10000000; echo "conc|counter|$t|atomic|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/concurrent" counter $t 10000000; echo "conc|counter|$t|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ cache; then
KEY=ns/op
echo "# LRU cache of 10 k entries over 20 k keys, 1 M operations per thread, 90% gets: conc|cache|threads|variant|ns per op|hit rate (sgcl: concurrent::cache; mutex: unordered_map and a list under a mutex, exact LRU; Go and Java have none in their standard libraries)"
for t in 1 4 16 32 64; do
    want sgcl && { run "$BIN/bench_concurrent" cache sgcl $t 10000 1000000; echo "conc|cache|$t|sgcl|$(field ns/op)|$(field hits)|rss=${RSS}MB"; }
    want shared && { run "$BIN/bench_concurrent" cache mutex $t 10000 1000000; echo "conc|cache|$t|mutex|$(field ns/op)|$(field hits)|rss=${RSS}MB"; }
done
echo "# get_or_load's hit, co_awaited in one task over a full cache of 10 k: conc|cacheload|1|sgcl|ns per call (no reference: Go and Java have no cache with a load)"
want sgcl && { run "$BIN/bench_concurrent" cacheload sgcl 1 10000 2000000; echo "conc|cacheload|1|sgcl|$(field ns/op)|rss=${RSS}MB"; }
echo "# get_or_load's miss, co_awaited in one task, every key new over a full cache of 10 k: conc|cacheloadmiss|1|sgcl|ns per call (the flight, the load, the put evicting the oldest; no reference, as cacheload)"
want sgcl && { run "$BIN/bench_concurrent" cacheloadmiss sgcl 1 10000 1000000; echo "conc|cacheloadmiss|1|sgcl|$(field ns/op)|rss=${RSS}MB"; }
fi

if case_ bcast; then
KEY=ns/op
echo "# broadcast, one sender of 1 M values, the subscribers receiving them all: conc|bcast|subscribers|variant|ns per value|received (sgcl: broadcast, the subscribers threads; task: the subscribers sgcl::tasks on the scheduler; Go: a channel per subscriber, a goroutine each, the sender sending every value to each, its library having no broadcast; Java has none either)"
for k in 1 4 16 64; do
    want sgcl && { for v in sgcl task; do run "$BIN/bench_concurrent" bcast $v $k 1024 1000000; echo "conc|bcast|$k|$v|$(field ns/op)|$(field received)|rss=${RSS}MB"; done; }
    want go && { run "$T/concurrent" bcast $k 1024 1000000; echo "conc|bcast|$k|go|$(field ns/op)|$(field received)|rss=${RSS}MB"; }
done
fi

if case_ im; then
echo "# immutable containers against immer, one thread (bench_immutable; the immer variants need -DSGCL_IMMER_INCLUDE): im|vector|variant|ns push_back (a version each)|ns get at random|ns set (a version each)|ns per element built at once"
for v in sgcl immer immer-unsafe; do want_im "$v" && { run "$BIN/bench_immutable" vector "$v" 1000000; echo "im|vector|$v|$(field push_back)|$(field get)|$(field set)|$(field build)|rss=${RSS}MB"; }; done
echo "# im|list|variant|ns push_front (a version each, 1 M)|ns per element walked|ns pop_front (a version each)"
for v in sgcl std; do want "$v" && { run "$BIN/bench_immutable" list "$v" 1000000; echo "im|list|$v|$(field push_front)|$(field walk)|$(field pop_front)|rss=${RSS}MB"; }; done
echo "# im|map|variant|ns insert (a version each, 200 k random long keys)|ns find|ns per element built at once (std: std::map in place)"
for v in sgcl immer immer-unsafe std; do want_im "$v" && { run "$BIN/bench_immutable" map "$v" 200000; echo "im|map|$v|$(field insert)|$(field find)|$(field build)|rss=${RSS}MB"; }; done
echo "# im|map-builder|variant|ns per element built through the builder (200 k random long keys; immer: its transient)|ns find in the map built|ns per change of an edit through one builder (a tenth of the keys set, a tenth erased)|ns per change made a version each"
for v in builder immer-builder; do { [ $v = builder ] && want sgcl; } || { [ $v = immer-builder ] && want_im immer; } || continue; run "$BIN/bench_immutable" map "$v" 200000; echo "im|map-builder|$v|$(field build)|$(field find)|$(field edit)|$(field edit_each)|rss=${RSS}MB"; done
echo "# im|flex|variant|ns concat of two vectors of 500 k|ns per cut (take, drop) at random|ns per insert or erase at random (a version each)|ns get at random in the edited vector|ns per element walked (immer: flex_vector)"
for v in sgcl immer immer-unsafe; do want_im "$v" && { run "$BIN/bench_immutable" flex "$v" 1000000; echo "im|flex|$v|$(field concat)|$(field cut)|$(field edit)|$(field get)|$(field walk)|rss=${RSS}MB"; }; done
echo "# im|algebra|variant|us merge|us intersect|us subtract|us filter (half kept)|us diff: a map of 200 k and a version a hundredth changed, erased and added (loop: the builder element by element; immer: its diff, the loop over its transient for the rest)"
for v in sgcl loop immer; do { [ $v = immer ] && ! want_im immer; } && continue; { [ $v != immer ] && ! want sgcl; } && continue; run "$BIN/bench_immutable" algebra "$v" 200000; echo "im|algebra|$v|$(field merge)|$(field intersect)|$(field subtract)|$(field filter)|$(field diff)|rss=${RSS}MB"; done
fi


if case_ async; then
KEY=ns/op
echo "# the async module on the scheduler: async|case|variant|ns per operation (yield: a worker's yield; exyield: an executor's; strand: a round trip on_workers + on(strand); excreate: an executor made and destroyed; strandpost: a task posted onto a strand from a thread; blocking: spawn_blocking(f).wait() from a thread; blockingco: co_await spawn_blocking(f), Go: a goroutine and a channel for both; blockingpaced: the blocking case once a millisecond, the 1 ms included (its cpu= is the pool's spin); blockingburst: 64 jobs at once from a thread, then waited for, per job (Go: 64 goroutines); blockingmany: 8 tasks each submitting 64 jobs at once and awaiting them, past the pool's cap, per job (Go: 8 goroutines starting 64 each); goblocking: 64 go_blocking jobs at once from a thread, each counting itself, the thread yielding until they ran, per job (Go: 64 goroutines; DESIGN 1432); await: a task that returns at once, awaited; spawn: one spawned and awaited; fanout: 64 tasks spawned at once by a task and awaited, per task (Go: 64 goroutines sending on one channel); fanoutmany: as many tasks as the cores each spawning 64 at once and awaiting them, the children stolen by the other workers, per task (Go: as many goroutines as runtime.NumCPU() starting 64 each); extwake: a task woken from the main thread through a channel of one, the thread spinning on the task's answer, per wake (Go: a goroutine locked to its thread, whose spin keeps the receiver in its P until another P steals it: not the same work); startstop: a task spawned and waited for, then scheduler::stop(), per cycle (no Go counterpart); whenall: when_all of two, per task; timeout: with_timeout(t, 1h) of a task that returns at once, per race; select: a channel case served at once beside a timeout case of an hour; after, at: 1 M timers an hour and up to 18 minutes ahead armed from the main thread and kept, the wheel growing from none, per add (Go: time.NewTimer, kept; DESIGN 1523); every: every(1h, f) started and stopped, per pair (Go: a goroutine on a time.Ticker and a stop channel); timersmany: twice the cores of plain threads on the one shard of the threads that are no worker, a deadline an hour ahead armed and stopped (stop_after, request_stop), per pair, the whole run (Go: goroutines, time.AfterFunc and Stop); timersgrow: the same threads each arming its share of 1 M deadlines an hour ahead at once and keeping them, then stopping them all: the shard's heap grown under all of them, one growth at a time, per deadline (Go: goroutines, time.AfterFunc kept, then Stop); cv: a turn handed between two tasks through a condition variable; pingpong: two tasks over two rendezvous channels, per hop; pingpongth: the same on two threads, send().wait() and receive().wait() (Go: pingpong); selpingpong: pingpong with every receive a select of the channel's case and a case that never comes, which registers, publishes and parks, per hop; selpingpongth: the same on two threads, select().wait() (Go: goroutines for both); generator: an async::generator's value; mutex: an uncontended async lock; mutexth: the same on a thread, scoped_lock().wait() and the guard (Go: sync.Mutex for both); descsend: a plain thread writing 512 MiB into a socket through io's descriptor, 64 KiB a call, a wait for room on every EAGAIN, against a reader thread taking 4 KiB a call, per MiB (Go: a goroutine writing through a net.Conn, the reader a goroutine); descturn: one plain thread reading 16 sockets in turn through io's descriptors, a byte a round from the main thread to the next socket, per round (on kqueue the thread's wait moves from number to number in its own kernel queue; Go: one goroutine reading through net.Conns); pollcancel: readable() of a pipe with nothing to read and cancel_waits of it, the event waited for on a thread, per wait (no Go counterpart: Go's poller has no cancel of a wait); Go: goroutines, time.After, sync.Cond, a generator pulled through iter.Pull (a range-over-func loop is compiled into a plain loop, not the same work); Java: virtual threads, CompletableFuture.orTimeout, SynchronousQueue, Condition)"
for c in yield exyield strand excreate strandpost blocking blockingco blockingpaced blockingburst goblocking blockingmany await spawn fanout fanoutmany extwake startstop whenall timeout select after at every timersmany timersgrow cv pingpong pingpongth selpingpong selpingpongth generator mutex mutexth descsend descturn pollcancel; do
    want sgcl && { run "$BIN/bench_async" $c sgcl; echo "async|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    case $c in exyield|strand|excreate|strandpost|startstop|pollcancel) continue;; esac
    want go && { run "$T/async" $c; echo "async|$c|go|$(field ns/op)|rss=${RSS}MB"; }
    case $c in select|after|at|every|timersmany|timersgrow|pingpongth|selpingpong|selpingpongth|generator|blocking|blockingco|blockingpaced|blockingburst|goblocking|blockingmany|fanout|extwake|descsend|descturn) continue;; esac
    want java-zgc && { run "${JAVA[@]}" -Xmx256m Async $c; echo "async|$c|java-zgc|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# async|sleeplat-<d>-x<tasks>|variant|ns a wake is late, the median (sleep_until(now + d) in each of the tasks, the time read once the task runs again less the deadline; Go: time.Sleep in goroutines)"
for d in 50 1000 10000; do
    for k in 1 64; do
        want sgcl && { run "$BIN/bench_async" sleeplat sgcl 0 $d $k; echo "async|sleeplat-${d}us-x$k|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        want go && { run "$T/async" sleeplat 0 $d $k; echo "async|sleeplat-${d}us-x$k|go|$(field ns/op)|rss=${RSS}MB"; }
    done
done
KEY=ns
echo "# async::delay_queue beside the delay cases (DESIGN 1509): delay|case|variant|ns per element (remove: 100 k elements an hour ahead taken back by their keys, the removes alone; insert_arm: a new queue, one element an hour ahead whose insert arms the queue's timer, and the close that cancels it, per round (DESIGN 1523); string_insert_receive: insert_receive of 200 k strings; string_insert: its inserts alone, an hour ahead; string_close: the close of 100 k strings; threads: as many senders as the cores inserting 20 k strings each, due at once, half as many receivers plus two taking them by receive().wait(), the whole run; Go: the same heap, heap.Remove, the heap under a sync.Mutex with a sync.Cond for the threads)"
for c in delay_remove delay_insert_arm delay_string_insert_receive delay_string_insert delay_string_close delay_threads; do
    want sgcl && { run "$BIN/bench_delay" $c; echo "delay|$c|sgcl|$(field ns)|rss=${RSS}MB"; }
    want go && { run "$T/delay" $c; echo "delay|$c|go|$(field ns)|rss=${RSS}MB"; }
done
KEY=ns/op
fi

if case_ sketch; then
KEY=ns/op
echo "# the concurrent module's sketches: sketch|case|variant|ns per operation (bloom_add, bloom_contains: a filter for a million at 1%; bloom_count: approximate_count of 9.6 Mbit; hll_add, hll_estimate, hll_merge: precision 14; cms_add, cms_estimate: e/0.001 x ln 100; bloom_addpar: 8 threads on one filter, SGCL only; Go: the same structures written out single-threaded over github.com/zeebo/xxh3)"
for c in bloom_add bloom_contains bloom_count hll_add hll_estimate hll_merge cms_add cms_estimate bloom_addpar; do
    want sgcl && { run "$BIN/bench_sketches" $c sgcl; echo "sketch|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    [ $c = bloom_addpar ] && continue
    want go && { run "$T/sketches" $c; echo "sketch|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ coordination; then
KEY=ns/op
echo "# the async module's coordination of callers: coordination|case|variant|ns per operation (allow: rate_limiter::allow() with the tokens always there; deny: allow() of an empty bucket; allowpar: allow() from 8 threads on one bucket, per call; waitnow: co_await wait() with the tokens there; paced: co_await wait() at 10000 a second, burst 1, per wait, 100 us exact; sfsolo: singleflight run(key, f).wait(), one caller; sftask: the same co_awaited; sfpar: 8 threads on 16 keys, per call; sfshared: 8 tasks on one key, f 2 us of work, per caller's call; retryok: retry(f).wait() of an f that succeeds at once; retrytask: the same co_awaited; retryfail: three failures then a value, waits of zero; semone: semaphore acquire(1).wait() and release(1), nobody waiting; semweighted: 8 tasks taking 1 to 8 of 16 permits, per acquire and release; grouplimit: a task_group of 8 at once, children that yield once, per child; barrier: 4 tasks, per phase; poolget: an idle resource's get and return, per pair; poolgetref: the same of a resource holding a tracked word (Go: a pointer); poolpar: 16 tasks on a pool of 4, per get; breaker: a call through a closed circuit breaker; debounce, throttle: calls in a burst, per call; watchsend: watch::send with nobody waiting; watchload: receiver::load(); watchpong: two tasks each waiting on changed() of the other's watch, per round trip; Go: the algorithms of golang.org/x/time/rate and golang.org/x/sync/singleflight written out, a retry loop of the same policy, golang.org/x/sync/semaphore's Weighted and errgroup's SetLimit written out, a barrier of a mutex and a condition, database/sql's pool, sony/gobreaker's breaker, a timer reset per debounced call, a watch as an atomic.Pointer and a channel closed per version)"
for c in allow deny allowpar waitnow paced sfsolo sftask sfpar sfshared retryok retrytask retryfail semone semweighted grouplimit barrier poolget poolgetref poolpar breaker debounce throttle watchsend watchload watchpong; do
    want sgcl && { run "$BIN/bench_coordination" $c sgcl; echo "coordination|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/coordination" $c; echo "coordination|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ many; then
KEY=ns/op
K2=$(( 2 * $(sysctl -n hw.ncpu) ))
echo "# many threads at once against one (RULES 7, DESIGN 1122, 1123): many|case|threads|variant|ns per operation|the process's CPU seconds (threads: 1, then twice the cores; extwakemany: threads each waking a task of their own through a channel of one, per wake; pollmany: tasks waiting for readability of one pipe through readable() (on kqueue the reactor's list under its mutex), a round driven by the main thread, per round; descmany: plain threads reading one socket a byte at a time through io's descriptor (on kqueue each thread in a kernel queue of its own, on the slot's list of threads, two of them with the number registered by edges, the last of them to leave handing it on (DESIGN 1452); elsewhere the first in the slot's word, the others on its list), a byte a round written by the main thread, per round; descaway (twice the cores alone): descmany's readers, but a thread that read a byte stays away until 12 more were read by the others, the shape of a pool of threads on one descriptor and the guard of DESIGN 1452's trade (two registered threads woken where the reader does not come back), per round; the thread away sleeps on a word of its own and is woken through the kernel where Go's twin wakes a parked goroutine, so its Go column is no like-for-like comparison; blockingth: spawn_blocking(f).wait() from the threads, per job; selmanyth: threads receiving by select().wait() of a rendezvous's case and one that never comes, as many threads sending, per element; bcastmany: threads sending into a broadcast of 16, a task reading, per send; sfmany: threads running one singleflight key, per call; setlimitmany: set_limit then allow on one rate limiter, per pair; semth: acquire and release of a semaphore of 4, per pair; cacheweighted: puts of one key of a weighted cache, per put (mutex: a std::map under a std::mutex); reopenmany: reopen of one rotating file, per reopen; pingpongmany: TCP pairs of tasks, 64 B there and back, per round trip; pingpong_threadmany: TCP pairs of plain threads, a net client's blocking loop (connection::write, read_full) against a server thread (read, write), no delay, 64 B there and back, per round trip (Go: goroutines with blocking Read and Write); pipe_pingpongmany: the same over connection::in_memory; Go: goroutines doing the same work, none for pollmany, bcastmany, cacheweighted and reopenmany)"
for t in 1 $K2; do
    for c in extwakemany:400000 pollmany:100000 descmany:100000 blockingth:200000 bcastmany:2000000 selmanyth:400000; do
        n=${c#*:}; c=${c%%:*}
        want sgcl && { run "$BIN/bench_async" $c sgcl $n $t; echo "many|$c|$t|sgcl|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
        case $c in pollmany|bcastmany) continue;; esac
        want go && { run "$T/async" $c $n $t; echo "many|$c|$t|go|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
    done
    for c in sfmany:2000000 setlimitmany:1000000 semth:400000; do
        n=${c#*:}; c=${c%%:*}
        want sgcl && { run "$BIN/bench_coordination" $c sgcl $n $t; echo "many|$c|$t|sgcl|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
        want go && { run "$T/coordination" $c $n $t; echo "many|$c|$t|go|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
    done
    for v in sgcl mutex; do
        want sgcl && { run "$BIN/bench_concurrent" cacheweighted $v $t 1 2000000; echo "many|cacheweighted|$t|$v|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
    done
    KEY=ns   # reopenmany prints ns=, not ns/op=
    want sgcl && { run "$BIN/bench_slog" reopenmany "$T/reopenmany.log" $t 9600; echo "many|reopenmany|$t|sgcl|$(field ns)|$(field cpu)|rss=${RSS}MB"; rm -f "$T"/reopenmany.log*(N); }
    KEY=ns/op
    want sgcl && { run "$BIN/bench_net" pingpongmany sgcl 400000 $t; echo "many|pingpongmany|$t|sgcl|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
    want go && { run "$T/net" pingpongmany 400000 $t; echo "many|pingpongmany|$t|go|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
    want sgcl && { run "$BIN/bench_net" pingpong_threadmany sgcl 200000 $t; echo "many|pingpong_threadmany|$t|sgcl|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
    want go && { run "$T/net" pingpong_threadmany 200000 $t; echo "many|pingpong_threadmany|$t|go|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
    want sgcl && { run "$BIN/bench_simnet" pipe_pingpongmany sgcl 2000000 $t; echo "many|pipe_pingpongmany|$t|sgcl|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
    want go && { run "$T/simnet" pingpongmany 2000000 $t; echo "many|pipe_pingpongmany|$t|go|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
done
want sgcl && { run "$BIN/bench_async" descaway sgcl 100000 $K2 12; echo "many|descaway|$K2|sgcl|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
want go && { run "$T/async" descaway 100000 $K2 12; echo "many|descaway|$K2|go|$(field ns/op)|$(field cpu)|rss=${RSS}MB"; }
fi

if case_ io; then
KEY=ns/op
echo "# the io module, a child process: io|case|variant|ns per operation (run: command(\"true\").run() from a thread, posix_spawn and a wait; output: command(\"echo\", \"hello\").output(), a pipe and a copying task; asyncrun: async_run() from a task, the exit on the reactor; parallel: 32 async_run() of true in flight; Go: os/exec, Run, Output, 32 goroutines)"
for c in run output asyncrun parallel; do
    want sgcl && { run "$BIN/bench_io" $c sgcl; echo "io|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/exec" $c; echo "io|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# the io module, the streams (DESIGN 763): io|case|variant|ns per operation (read: read(4 KB) of a file of 1 MB, Go: *os.File.Read; readvalue: the same through an io::reader value, Go: the io.Reader interface; readbuf: read(64 bytes) of an io::buffer of 1 MB, Go: bytes.Reader; readbufvalue: through io::reader, Go: io.Reader; readall: read_all of the buffer through io::reader, Go: io.ReadAll; copybuf: io::copy of the buffer into io::discard, Go: io.Copy into io.Discard; copyfile: io::copy of the file into /dev/null, Go: io.Copy; writetext: a 24-byte literal written to a buffer through io::writer, Go: io.WriteString; nullwrite64k, nullwrite64: write of 64 KB and of 64 bytes to /dev/null, Go: *os.File.Write)"
for c in read readvalue readbuf readbufvalue readall copybuf copyfile writetext nullwrite64k nullwrite64; do
    want sgcl && { run "$BIN/bench_io" $c sgcl; echo "io|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    gc=$c; [ $c = read ] && gc=read4k
    want go && { run "$T/streams" $gc; echo "io|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# the io module, glob: io|case|variant|ns per operation (globmatch: glob_pattern(\"*/[a-m]*_test.go\").match of 1000 paths in turn, Go: filepath.Match; globwalk: io::glob(\"<tree>/*/*/*.txt\") over 20 x 20 directories of 15 files, Go: filepath.Glob; globstar: io::glob(\"<tree>/**/*.txt\"), no Go side, Go has no **; watch: io::watch, a file written to its event received, no Go side, none in its standard library; watchrate: io::watch of 1000 files written in turn, per event received, no Go side; textwake, textwake1000: watch_text_files of 10 and 1000 files, a save to the version holding it, no Go side; followwake: a follower's read waiting at the end of its file, from an append of one byte to the read returning it, no Go side; walkdir: walk_dir over globwalk's tree, every entry counted, Go: filepath.WalkDir; pathglob: path::glob of globwalk's pattern, Go: filepath.Glob)"
for c in globmatch globwalk globstar watch watchrate textwake textwake1000 followwake walkdir pathglob; do
    want sgcl && { run "$BIN/bench_io" $c sgcl; echo "io|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    [ $c = globstar ] || [ $c = watch ] || [ $c = watchrate ] || [ $c = textwake ] || [ $c = textwake1000 ] || [ $c = followwake ] && continue
    gc=$c; [ $c = pathglob ] && gc=globwalk
    want go && { run "$T/glob" $gc; echo "io|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# the io module, the system (phase 1b): io|case|variant|ns per operation (lookupuid, lookupname, groupids: lookup_user and group_ids, Go: os/user; atomicwrite: write_file of 4 KB with {.atomic = true}, Go: CreateTemp, Write, Sync, Rename, the directory's Sync; tempfile: temp_file(dir, \"t-*.tmp\"), closed and removed, Go: os.CreateTemp, Close, Remove; plainwrite: write_file of 4 KB, Go: os.WriteFile; copydir: copy_dir of 10 x 20 files of 4 KB to a new path (clonefile on APFS), copydirwalk: into a directory that exists (the walk), Go: os.CopyFS both; removeall: remove_all of copydir's tree, its making not timed, Go: os.RemoveAll; diskusage: disk_usage(\"/\"), Go: syscall.Statfs; datadir: data_dir(), Go: os.UserConfigDir; cores: logical_cores(), Go: runtime.NumCPU; fsmemread: io::fs of memory_fs, read_file of 4 KB, Go: testing/fstest.MapFS; fsdirread: dir_fs, read_file of 4 KB, Go: os.DirFS and fs.ReadFile; fsmemstat, fsmemstatkept, fsdirstat, fsdirstatkept: io::fs stat of a literal and of a kept name on memory_fs and dir_fs, Go: fs.Stat; fsmemreadkept, fsdirreadkept: read_file of a kept name, Go: fs.ReadFile; fsdiropenkept: dir_fs open of a kept name and close, Go: Open and Close; pathext, pathextkept, pathextlong, pathextslice: path::ext of a literal, a kept string, a const char* of 300 bytes, a piece of a kept string, Go: filepath.Ext; join2, join5: path::join of two and five kept strings, Go: filepath.Join; readdir: read_dir of 20 files, Go: os.ReadDir; readfile: read_file of 4 KB, Go: os.ReadFile; exists, existskept, existslong: exists(\"/usr\") the same three ways, the long path 302 bytes, Go: os.Stat; statkept: stat(\"/usr/bin\") of a kept string, Go: os.Stat; openkept: open and close of a short kept path, Go: os.Open and Close; readtextfiles: read_text_files over a dir_fs of 1000 files of 64 B, Go: fs.WalkDir over os.DirFS, fs.Stat, fs.ReadFile, utf8.Valid; fsfilereadat: read_at of 4 KB from a file a dir_fs opened, Go: os.Root.Open and ReadAt; parsefloat: the reading of a float as io::flags takes it, sixteen texts in turn (decimal, hexadecimal, separators, the special words), Go: strconv.ParseFloat(s, 64))"
for c in lookupuid lookupname groupids atomicwrite plainwrite tempfile copydir copydirwalk removeall diskusage datadir cores fsmemread fsdirread fsmemstat fsmemstatkept fsdirstat fsdirstatkept fsmemreadkept fsdirreadkept fsdiropenkept pathext pathextkept pathextlong pathextslice join2 join5 readdir readfile exists existskept existslong statkept openkept readtextfiles fsfilereadat parsefloat; do
    want sgcl && { run "$BIN/bench_io" $c sgcl; echo "io|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    gc=$c; [ $c = copydirwalk ] && gc=copydir
    want go && { run "$T/system" $gc; echo "io|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ math; then
KEY=ns/op
echo "# the math module: math|op|n|variant|ns per operation (big_integer: add, mul, sqr, div of n limbs, tostr and parse of n decimal digits, sum += x of n limbs, fact of n, pow, modpow of n bits, gcd, modinv, sqrt, prime of n bits, pi, factorial, binomial, fib, harmonic; random: one draw, shuffle of a thousand; Go: math/big and math/rand/v2 ChaCha8)"
for c in "add 1" "add 100" "mul 10" "mul 100" "mul 1000" "mul 10000" "sqr 100" "sqr 3000" "div 100" "div 1000" "div 10000" "tostr 10000" "tostr 1000000" "parse 10000" "parse 1000000" "sum 100" "fact 1000" "pow 1000" "modpow 1024" "modpow 2048" "modpow 4096" "gcd 100" "gcd 1000" "modinv 100" "modinv 1000" "sqrt 1000" "sqrt 10000" "prime 1024" "pi 10000" "pi 100000" "factorial 100000" "binomial 10000" "fib 1000000" "harmonic 10000" "small 0" "uint64 0" "intn 0" "double 0" "normal 0" "shuffle 0"; do read -r op n <<< "$c"
    want sgcl && { run "$BIN/bench_math" sgcl $op $n; echo "math|$op|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/math" $op $n; echo "math|$op|$n|go|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# decimal: math|op|n|variant|ns per operation (n digits, two after the point: dadd, daddmix (scales 2 and 4), dmul, dmoney (a product rescaled to cents), ddiv (the quotient to n digits), dsqrt (the root of 2 to n digits), dparse, dformat, dsum (per term); python: Python's decimal over libmpdec, the interpreter's cost in every number; go-rat: big.Rat holding the same values, for orientation, Go having no decimal)"
for c in "dadd 10" "dadd 1000" "daddmix 10" "dmul 10" "dmul 1000" "dmoney 10" "ddiv 28" "ddiv 1000" "dsqrt 28" "dsqrt 1000" "dparse 10" "dparse 1000" "dformat 10" "dformat 1000" "dsum 10"; do read -r op n <<< "$c"
    want sgcl && { run "$BIN/bench_math" sgcl $op $n; echo "math|$op|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want python && { run python3 benchmarks/math/decimal_python.py $op $n; echo "math|$op|$n|python|$(field ns/op)|rss=${RSS}MB"; }
    want go && [[ $op != dsqrt ]] && { run "$T/math" $op $n; echo "math|$op|$n|go-rat|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# money: math|op|n|variant|ns per operation (an amount of n digits, two after the point, in PLN: mconvert into EUR, mmove a move, mgrow push_back into a growing vector and msum total += part, per element, mtostr to_string, mformat {}, mformatw {:>24}, mformatto {} into a buffer; go: an amount of int64 minor units written by fmt, big.Rat for mconvert; no Go side for the moves, the growth and the sum)"
for c in "mconvert 10" "mmove 10" "mmove 40" "mgrow 10" "msum 10" "mtostr 10" "mtostr 40" "mformat 10" "mformat 40" "mformatw 10" "mformatto 10"; do read -r op n <<< "$c"
    want sgcl && { run "$BIN/bench_math" sgcl $op $n; echo "math|$op|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && [[ $op != mmove && $op != mgrow && $op != msum && $n -le 18 ]] && { run "$T/math" $op $n; echo "math|$op|$n|go|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# algebra: math|op|n|variant|ns per operation (mat4mul: a chain of 4x4 products; mat4apply: apply() to n vectors, per vector; affine: two transforms composed and a point through them; plain: the same arithmetic written plainly, as the compiler vectorizes it, against the NEON / SSE2 paths)"
for c in "mat4mul 0" "mat4apply 1000" "mat4apply 16" "affine 0"; do read -r op n <<< "$c"
    want sgcl && { run "$BIN/bench_math" sgcl $op $n; echo "math|$op|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; run "$BIN/bench_math" plain $op $n; echo "math|$op|$n|plain|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# curves: math|op|n|variant|ns per operation (ease: easing::ease, CSS's cubic-bezier solved; bounce: ease_in_out_bounce; flatten: a cubic of about 200 units within 0.25, per curve; curvelen: its length to 1e-3; no reference)"
for op in ease bounce flatten curvelen; do
    want sgcl && { run "$BIN/bench_math" sgcl $op 0; echo "math|$op|0|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# big_float: math|op|n|variant|ns per operation (n the precision in bits: fadd, fmul, fdiv, fsqrt; ftext: the shortest decimal that reads back, Go's Text('g', -1); fparse: it read back; Go: math/big.Float)"
for c in "fadd 256" "fadd 10000" "fmul 256" "fmul 10000" "fdiv 256" "fdiv 10000" "fsqrt 256" "fsqrt 10000" "ftext 256" "ftext 2000" "fparse 256" "fparse 2000"; do read -r op n <<< "$c"
    want sgcl && { run "$BIN/bench_math" sgcl $op $n; echo "math|$op|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/math" $op $n; echo "math|$op|$n|go|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# statistics: math|op|n|variant|ns per value (ssummary, sdigest, shist: summary, t_digest, histogram add; squantile: one t_digest quantile, per query; smean, smedian, spct: mean, median, the 0.99 quantile of a million values; python: Python's statistics; no reference for the accumulators)"
for op in ssummary sdigest squantile shist smean smedian spct; do
    want sgcl && { run "$BIN/bench_math" sgcl $op 0; echo "math|$op|1000000|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want python && case $op in smean|smedian|spct) run python3 benchmarks/math/statistics_python.py $op; echo "math|$op|1000000|python|$(field ns/op)|rss=${RSS}MB";; esac
done
echo "# fft: math|op|n|variant|ns per transform (fft, fftf: a forward and an inverse complex transform of n doubles or floats, per transform; rfftf: forward_real of n floats; dftf: a complex float transform of a length not a power of two; the reference, Apple's vDSP, is measured outside the tree)"
for c in "fft 64" "fft 1024" "fft 65536" "fftf 64" "fftf 1024" "fftf 65536" "rfftf 1024" "rfftf 65536" "dftf 960" "dftf 1009" "dftf 15360"; do read -r op n <<< "$c"
    want sgcl && { run "$BIN/bench_math" sgcl $op $n; echo "math|$op|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# phase 1b: math|op|n|variant|ns per draw or per graph (rpoisson4, rpoisson100, rpoisson1e6: a Poisson variate of mean 4, 100 and 1e6; rbinom20, rbinom1000: binomial of 20 and 1000 trials, p 0.3; rweighted: an index of 16 weights by the alias table, rwalk: by a walk; rsample: 5 of 1 000 000; std: libc++'s poisson, binomial and discrete distributions (rwalk: a discrete_distribution made for each draw) and ranges::sample over mt19937_64; rzipf: Zipf s 1.1 over a million, Go: rand.Zipf on ChaCha8; gorder: the order of a DAG of 100 000 named nodes, 4 edges each, Go: Kahn's algorithm over maps written in the Go program; gcomponents: its components, no reference)"
for op in rpoisson4 rpoisson100 rpoisson1e6 rbinom20 rbinom1000 rweighted rwalk rsample; do
    want sgcl && { run "$BIN/bench_math" sgcl $op 0; echo "math|$op|0|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    run "$BIN/bench_math" std $op 0; echo "math|$op|0|std|$(field ns/op)|rss=${RSS}MB"
done
for op in rzipf gorder; do
    want sgcl && { run "$BIN/bench_math" sgcl $op 0; echo "math|$op|0|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/math" $op 0; echo "math|$op|0|go|$(field ns/op)|rss=${RSS}MB"; }
done
want sgcl && { run "$BIN/bench_math" sgcl gcomponents 0; echo "math|gcomponents|0|sgcl|$(field ns/op)|rss=${RSS}MB"; }
# DESIGN 1015: graph::add per add, of a random DAG (gadd) and under one hub of 20 000 successors (ghub); no reference
for op in gadd ghub; do want sgcl && { run "$BIN/bench_math" sgcl $op 0; echo "math|$op|0|sgcl|$(field ns/op)|rss=${RSS}MB"; }; done
# DESIGN 1419: topological_sorter over gorder's DAG driven to its end (gsort), per run, and of 4000 ready nodes let go of (gsortletgo), per sorter; no reference
for op in gsort gsortletgo; do want sgcl && { run "$BIN/bench_math" sgcl $op 0; echo "math|$op|0|sgcl|$(field ns/op)|rss=${RSS}MB"; }; done
fi

if case_ net; then
KEY=ns/op
echo "# the net module: net|case|variant|ns per operation (pingpong: 64 B there and back over one TCP connection, per round trip; pingpong_deadline: pingpong with the client's read deadline set before each round trip, each earlier than the one before, per round trip; pingpong_thread: pingpong with both ends plain threads, the client a net client's blocking loop (connection::write, read_full), no delay, per round trip (Go: goroutines with blocking Read and Write); pingpong_thread_tasks: the same client against a server of tasks (Go: pingpong_thread); stream: 1 GB one way, 32 KB writes, per byte; duplex: 64 MB each way at once over one TCP connection, both ends a reading task and a writing task (Go: goroutines), 1 KB writes and reads, per byte moved; connect: connect and accept on the loopback, the server's side closed first and its end read by the client before its close (the TIME_WAIT on the server's side), per connection; parse, format: ip_address against netip.Addr, per address; format_endpoint: endpoint::to_string against netip.AddrPort.String, per endpoint; url: net::url::parse against net/url; url_scheme, url_userinfo: url::parse of four URLs of schemes that are not special (amqp, nats, mqtt, ldap), without and with a userinfo; url_ctext, url_kept: url::parse of four short URLs given as C text and as kept strings (Go: one string); query_get_ctext, query_get_kept: query_params::get of four names in a query of four pairs (Go: url.Values.Get); dns_ip_ctext, dns_ip_kept: dns::lookup of an address, no resolver asked (Go: net.LookupIP); http_parse: a request head parsed; http_hello: a GET and its response over one kept connection; http_accept, http_accept_share: a GET on a connection of its own (Connection: close), the server's accept path each time, per connection, the second with max_connections_per_address 100 (DESIGN 1102; Go: the same work, no share); http_get, http_bearer, h2_get, h2_bearer: a GET built as a request and sent over one kept connection, HTTP/1.1 or HTTP/2 by prior knowledge, without and with Authorization: Bearer (the request's secret, DESIGN 1033); http_post, http_post_secret, h2_post, h2_post_secret: a token endpoint's exchange over one kept connection, HTTP/1.1 or HTTP/2, a form of 166 bytes and a JSON answer of 143 bytes, plain (set_body, text()) and as secrets (set_secret_body, set_secret_response, secret_text(); DESIGN 1608; Go: the plain work for both); http_dial, http_dial_fn: a GET whose answer closes its connection (Connection: close), so that the client dials for every request, the second through a dial function of the program (Go: Transport.DialContext), per request (DESIGN 1351); h2_timeouts: h2_get on a server with a read and a write timeout of 30 s, each stream's deadlines set from its head (DESIGN 1091); h2_upload, h2_download: a POST of a 32 KB body the handler reads whole, a GET of a 32 KB body the client reads whole, over one kept connection, HTTP/2 by prior knowledge, its frames of 16 KB past the read buffer's 8 KB (DESIGN 1388); h2_swing: h2_upload over 500 live connections, each its own client, taken in turn, each upload growing its connection's read buffer while the others hold theirs at rest, per request, no Go side (DESIGN 1412); h2_swing_at_once: the same uploads in rounds of 500 at once, one a connection, each round awaited whole, so that every connection's buffer grows and comes back together, per request, no Go side (DESIGN 1412); http_logged, h2_logged: http_get and h2_get with the server's access log and a request_log, both into a logger that drops the record (Go: the record written twice through log/slog into a handler that drops it; DESIGN 1244); serve_range, serve_ranges, serve_etag: a file of 1 MB served with a weak ETag (http::file_server; Go: http.ServeContent with the same tag), a range of 1000 bytes, two of 100 (multipart/byteranges), a 304 for If-None-Match, per request over one kept connection; serve_handler_range, serve_handler_etag: the same range and 304 by the handler alone into a recorder, no network (Go: httptest around http.ServeContent); mw_none, mw_chain_filter, mw_chain_around, mw_csrf: a handler of \"hello\" into a recorder through the routing alone, ten filters of use(), ten arounds awaiting next, csrf's origin check (Go: ten func(http.Handler) http.Handler; http.CrossOriginProtection), per request; auth_basic: a GET let in by basic_auth into a recorder (Go: r.BasicAuth before the handler); oauth2_get: http_hello through a token source's client, Authorization: Bearer of its token (Go: x/oauth2's Transport written with the standard library); oauth2_token: a token of the client credentials grant, client_secret_post, from an endpoint on the loopback (Go: the form POSTed with net/http, the answer through encoding/json); oidc_verify: an ID token of ES256 verified by a provider, its keys fetched once (Go: the JWS split, ecdsa.Verify and the claims checked by hand); compress_json, compress_stream: 64 KB of JSON through the compression middleware, gzip at the standard level, whole or in 16 flushed pieces, into a recorder (Go: compress/gzip.NewWriter in the handler); dns_parse: a DNS response of MX, TXT or SRV read as a stub resolver reads it, per message; dns_https_parse: a DNS response of two HTTPS records (RFC 9460) read and typed, per message (Go: a decoder written by hand); dns_lookup: a lookup of five MX records against a server on the loopback answering from memory, per lookup; dns_forward: dns_lookup through the module's name server forwarding to that server, its cache off, every question on the recursion path, per lookup, no Go side (DESIGN 1248); socks5_connect: a connection through a SOCKS5 server on the loopback, per connection; socks5_server: the same through the module's net::socks5::server (Go: its minimal server of socks5_connect); proxy_get: http_hello through a minimal HTTP forward proxy, per request; reverse_proxy_get: http_hello through the reverse proxy (http::reverse_proxy, Go's httputil.ReverseProxy), per request; reverse_proxy_stream: 1 MB in 16 flushed pieces through it, per request;multipart_parse, multipart_write: a form of 20 fields and a file of 1 MB read or written, per body; udp_multicast: 64 B through a group joined on the loopback interface, sent and received in turn, per datagram; tls_handshake: a TCP connection and a full TLS 1.3 handshake, X25519 and an ECDSA P-256 leaf, per connection; tls_resume: the same resumed from the session before; tls_mtls: a full handshake with a client certificate; tls_identity_for: tls_handshake with the server's identity given per hello by identity_for, raced against the handshake's deadline (Go: GetCertificate; DESIGN 1244); tls_ech: tls_handshake with Encrypted Client Hello (RFC 9849), DHKEM(X25519), HKDF-SHA256, AES-128-GCM; tls_stream: 1 GB one way over one TLS 1.3 connection, 32 KB writes and reads, per byte; tls_stream_chacha: the same with TLS_CHACHA20_POLY1305_SHA256, no Go side (Go's TLS 1.3 suites are not configurable); ws_echo: a WebSocket message of 64 B there and back, per round trip; ws_throughput: WebSocket messages of 1 MB one way, per message; sse_events: Server-Sent Events through one stream, per event; tls12_handshake: a full TLS 1.2 handshake to Go's server of 1.2 alone, both clients against the one server; tls12_resume: the same resumed from the session before, by the server's ticket; tls12_server_handshake, tls12_server_resume: tls_handshake and tls_resume of TLS 1.2, each side's client kept to 1.2 against its own server; tls12_stream: tls_stream over TLS 1.2, AES-128-GCM; tls_duplex: duplex over one TLS 1.3 connection; cookie_jar: two Set-Cookie put in a jar of 20 cookies and the Cookie field of the same URL read, per request (Go: net/http/cookiejar with a nil PublicSuffixList, this jar with its embedded list); public_suffix: registrable_domain of a mix of eight hosts, per host, no Go side: x/net/publicsuffix is not in the module cache; ocsp_verify: an OCSP response of a delegated responder parsed and verified, per response; crl_1k, crl_100k: a CRL of 1000 or 100000 entries parsed, its signature checked, its last serial looked up, per list; tls_staple: tls_handshake with the server's OCSP staple verified by the client; tls_nostaple: the same handshake without; dot_lookup, doh_lookup: dns_lookup over DNS over TLS and over HTTPS (HTTP/2) to a server on the loopback, one kept connection, per lookup (Go: clients written by hand over crypto/tls and net/http); mdns_parse, mdns_build: an mDNS response of a PTR, SRV, TXT, A and AAAA read and written, per message (Go: a codec written by hand); mdns_roundtrip: a legacy unicast query to the loopback group answered by the responder, per round trip (Go: a minimal responder written by hand))"
# tls12_handshake, tls12_resume: one Go server of TLS 1.2 alone for both clients (tls12_server_*: each side's own server)
"$T/net" tls12_server > "$T/tls12_server.out" & TLS12=$!
for i in $(seq 1 100); do grep -q port "$T/tls12_server.out" 2>/dev/null && break; sleep 0.05; done
export SGCL_TLS12_SERVER="127.0.0.1:$(awk '/port/{print $2}' "$T/tls12_server.out")"
for c in pingpong pingpong_deadline pingpong_thread pingpong_thread_tasks stream duplex connect parse format format_endpoint url url_scheme url_userinfo url_ctext url_kept query_get_ctext query_get_kept dns_ip_ctext dns_ip_kept http_parse http_hello http_accept http_accept_share http_get http_bearer h2_get h2_bearer http_post http_post_secret h2_post h2_post_secret http_dial http_dial_fn h2_timeouts h2_upload h2_download h2_swing h2_swing_at_once http_logged h2_logged serve_range serve_ranges serve_etag serve_handler_range serve_handler_etag mw_none mw_chain_filter mw_chain_around mw_csrf auth_basic oauth2_get oauth2_token oidc_verify compress_json compress_stream dns_parse dns_https_parse dns_lookup dns_forward socks5_connect socks5_server proxy_get reverse_proxy_get reverse_proxy_stream multipart_parse multipart_write udp_multicast tls_handshake tls_resume tls_mtls tls_identity_for tls_ech tls_stream tls_stream_chacha tls12_server_handshake tls12_server_resume tls12_stream tls_duplex ws_echo ws_throughput sse_events tls12_handshake tls12_resume cookie_jar public_suffix dot_lookup doh_lookup mdns_parse mdns_build mdns_roundtrip; do
    want sgcl && { run "$BIN/bench_net" $c sgcl; echo "net|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    [ $c = public_suffix ] && continue   # no Go side
    [ $c = tls_stream_chacha ] && continue   # no Go side: Go's TLS 1.3 suites are not configurable
    [ $c = dns_forward ] && continue   # no Go side: no DNS server in Go's standard library
    [ $c = h2_swing ] && continue   # no Go side: the counted blocks' swing between connections (DESIGN 1412)
    [ $c = h2_swing_at_once ] && continue   # no Go side: the same swing summed over the connections at once (DESIGN 1412)
    [ $c = pingpong_thread_tasks ] && { want go && { run "$T/net" pingpong_thread; echo "net|$c|go|$(field ns/op)|rss=${RSS}MB"; }; continue; }   # Go has no tasks apart from its goroutines: pingpong_thread
    [ $c = socks5_server ] && { want go && { run "$T/net" socks5_connect; echo "net|$c|go|$(field ns/op)|rss=${RSS}MB"; }; continue; }   # Go has no SOCKS5 server: its minimal one
    want go && { run "$T/net" $c; echo "net|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
kill $TLS12 2>/dev/null
# revocation: the Go side is benchmarks/go/ocsp, a module of its own (golang.org/x/crypto/ocsp; its go.mod
# written when missing, built from the module cache: GOFLAGS=-mod=mod, GOPROXY=off works offline); the CRLs
# of both sides made by it
[ -f benchmarks/go/ocsp/go.mod ] || printf 'module ocspbench\n\ngo 1.26\n\nrequire golang.org/x/crypto v0.31.0\n' > benchmarks/go/ocsp/go.mod
(cd benchmarks/go/ocsp && GOFLAGS="${GOFLAGS:--mod=mod}" go build -o "$T/ocsp" .)
mkdir -p "$T/crl" && capped "$T/ocsp" crl_make "$T/crl"
export SGCL_CRL_DIR="$T/crl"
for c in ocsp_verify crl_1k crl_100k tls_staple tls_nostaple; do
    want sgcl && { run "$BIN/bench_net" $c sgcl; echo "net|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/ocsp" $c; echo "net|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ net_more; then
KEY=ns/op
echo "# the net module's phase 1b additions: net_more|case|variant|ns per operation (srv_routes: a server made and 40 routes \"GET /r<i>/{name}\" registered, per route (Go: a ServeMux and HandleFunc); srv_serve_close: a server serving a unix socket's listener, one GET over a new connection, the server closed and its serve awaited, per cycle (Go: http.Server Serve of a unix listener, a client without keep-alive dialling it, Close); proxy_header: a PROXY v2 header with two TLVs and CRC32C and a v1 line read in turn, per header (Go: a reader by hand); fwd_proxy_get: http_hello through the module's http::forward_proxy, per request (Go: httputil.ReverseProxy as a forward proxy, the absolute-form URL kept; bench net's proxy_get is a minimal one by hand); put_stream_64k, put_stream_16m: a PUT of 64 KiB, of 16 MiB from an io::reader of that length to the module's server on the loopback, read to io::discard, per request (Go: an http.Client PUT of a bytes.Reader, io.Copy to io.Discard); put_mem_16m: the same of 16 MiB of a string in memory (Go: the same bytes.Reader); ip_set_contains, prefix_map_lookup: 1000 IPv4 and 1000 IPv6 networks, a mix of addresses looked up, per lookup (Go: a binary trie by hand over netip.Addr); scram_derive: StoredKey and ServerKey derived of a password, 4096 iterations, per derivation (Go: crypto/pbkdf2 and HMAC by hand); scram_exchange: a whole SCRAM-SHA-256 exchange of 4096 iterations, per exchange (Go: crypto/pbkdf2 and the messages by hand); bind_json, bind_form, bind_query: an order of 7 fields bound from a JSON body, a form, a query, per request (Go: encoding/json's Decoder, ParseForm or URL.Query and strconv); resp_json: the order written as JSON into a recorder (Go: json.Encoder); mw_security, mw_real_ip, mw_timeout: mw_none through security_headers, real_ip with three forwarded addresses, timeout (Go: the headers set by a wrapper, X-Forwarded-For read by hand, http.TimeoutHandler); bearer_jwt: an ES256 at+jwt access token let in by oidc::bearer_auth, per request (Go: the JWS checked by hand); hdr_get_ctext, hdr_get_kept: headers::get of four names in a head of ten fields, as C text and as kept strings, per lookup (Go: http.Header.Get); req_ctext, req_kept: http::request of a method and a URL, per request (Go: http.NewRequest); req_cookie_ctext, req_cookie_kept: request::cookie of four names in a Cookie field of four, per lookup (Go: Request.Cookie); jar_remove_ctext, jar_remove_kept: cookie_jar::remove of a name a jar of 20 does not hold, per call, no Go side: Go's jar has no remove; session_memory: a GET with a session cookie through sessions::in_memory into a recorder, per request, no Go side: Go's standard library has no sessions; ws_send_ctext64, ws_send_kept64, ws_send_ctext4k, ws_send_kept4k: websocket::send of a text of 64 B or 4 KiB from the program's thread, as a char array and as a kept string, to a counting server on the loopback, per message, no Go side: Go's standard library has no WebSocket; serve_file_kept: serve_file of a kept path, a range of 1000 bytes of a file of 1 MB into a recorder, per request (Go: http.ServeFile under httptest); basic_encode, basic_decode: Basic credentials of 32 bytes written by a client and read by a server, per field (Go: base64 as SetBasicAuth writes it, Request.BasicAuth); auth_line, auth_decode, auth_decode_2k: an AUTH PLAIN line of a response of 42 bytes written, the response read by a mail server, and one of 2 KiB read, per line (Go: encoding/base64); scram_parse: a SCRAM-SHA-256 verifier read, per parse (Go: split and decoded by hand); sse_c_key: the SSE-C key and its MD5 of an s3 request, per request (Go: DecodeString and md5.Sum); digest_md5, digest_sha256: Digest's response of RFC 2617's example, per response (Go: md5 or sha256 and encoding/hex by hand); jar_save_hex, jar_load_hex: a cookie jar of 20 values that are not UTF-8 written as JSON and read back, per save or load (no Go side))"
for c in srv_routes srv_serve_close proxy_header fwd_proxy_get put_stream_64k put_stream_16m put_mem_16m ip_set_contains prefix_map_lookup scram_derive scram_exchange bind_json bind_form bind_query resp_json mw_security mw_real_ip mw_timeout bearer_jwt hdr_get_ctext hdr_get_kept req_ctext req_kept req_cookie_ctext req_cookie_kept jar_remove_ctext jar_remove_kept session_memory ws_send_ctext64 ws_send_kept64 ws_send_ctext4k ws_send_kept4k serve_file_kept basic_encode basic_decode auth_line auth_decode auth_decode_2k scram_parse sse_c_key digest_md5 digest_sha256 jar_save_hex jar_load_hex; do
    want sgcl && { run "$BIN/bench_net_more" $c sgcl; echo "net_more|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    case $c in jar_remove_*|jar_save_hex|jar_load_hex|session_memory|ws_send_*) continue ;; esac   # no Go side
    want go && { run "$T/net_more" $c; echo "net_more|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ imap; then
KEY=ns/op
echo "# the net module's IMAP: imap|case|variant|ns per operation, both clients against the one server of the module (bench_imap server: INBOX of 1000 messages of 1 KB, Big of 100 of 10 KB); Go's standard library has no IMAP: its side is a minimal client by hand from RFC 9051, the standard library alone (imap_noop: NOOP there and back; imap_fetch_flags, imap_fetch_envelope: UID FETCH 1:* of INBOX, per message; imap_fetch_body: UID FETCH 1:* BODY.PEEK[] of Big, per message; imap_search: UID SEARCH FROM, per message searched; imap_append: APPEND of 2 KB, per message; imap_pipeline: 1000 NOOPs at once, per command, the server's rate)"
"$BIN/bench_imap" server > "$T/imap_server.out" & IMAPSRV=$!
for i in $(seq 1 100); do grep -q port "$T/imap_server.out" 2>/dev/null && break; sleep 0.05; done
export SGCL_IMAP_SERVER="127.0.0.1:$(awk '/port/{print $2}' "$T/imap_server.out")"
want sgcl && { run "$BIN/bench_imap" imap_login sgcl; echo "imap|imap_login|sgcl|$(field ns/op)|rss=${RSS}MB"; }   # no Go side (imap_login: a connection per operation, the login, LIST "*", LOGOUT)
for c in imap_noop imap_fetch_flags imap_fetch_envelope imap_fetch_body imap_search imap_append imap_pipeline; do
    want sgcl && { run "$BIN/bench_imap" $c sgcl; echo "imap|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/net" $c; echo "imap|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
kill $IMAPSRV 2>/dev/null
fi

if case_ netmem; then
echo "# memory per unit of the network servers and clients (DESIGN 558, third addendum): netmem|<case>-n<N>|variant|bytes per unit of the process's phys_footprint, the run of the median of RUNS|res=resident bytes per unit|live=bytes per unit the process counts itself (sgcl: the managed heap's live bytes after two full collections plus the malloc heap in use, split as managed= and malloc=; Go: HeapInuse plus StackInuse after two runtime.GC, split as heap= and stack=)|units=the units opened|active=the handlers waiting (or units held) the process counts|rss=its resident size at the end. N units opened after 8 of warm-up, a second's wait, each side measured alone in a process of its own from outside (proc_pid_rusage) by benchmarks/go/netmem, which drives both sides (server cases: it is the client; client cases: the server). tcp_idle: a task per connection reading into 1 KB; tls_idle: the same over TLS 1.3 (X25519, ECDSA P-256), established, idle; h1_idle: HTTP/1.1, a kept connection after one GET; h1_active: a POST of Content-Length 1000 of which 10 bytes came, the handler reading it whole; h2_idle: h2c, a connection after one GET, both servers' default of 250 streams; h2_idle_wide: the same with 10000 streams allowed; h2_stream: one h2c connection, N POSTs whose bodies never come, per stream; ws_idle: WebSocket after the upgrade, the handler waiting (Go: the minimal server of benchmarks/go/net by hand, its standard library having none); sse_sub: Server-Sent Events, one event sent, the stream held; imap_auth, smtp_ehlo, mqtt_idle, mqtt_sub: after LOGIN, after EHLO, after CONNECT, per subscription of one client (no Go side: no IMAP, SMTP or MQTT server in Go's standard library); tcp_c, tls_c: connections held by a client; h1_c, h2_c: one client's pooled idle connection to each of N origins; h2s_c: open streams of one h2c client (responses whose bodies are unread); task: a task (goroutine) waiting for one event"
export SGCL_NETMEM_BIN="$BIN/bench_mem_per_unit"
for c in tcp_idle tls_idle h1_idle h1_active h2_idle h2_idle_wide h2_stream ws_idle sse_sub imap_auth smtp_ehlo mqtt_idle mqtt_sub tcp_c tls_c h1_c h2_c h2s_c task; do
    for n in 1000 4000; do
        [ $c = h2_idle_wide ] && [ $n = 4000 ] && continue   # 1.8 MB a connection: 7 GB at 4000
        want sgcl && capped "$T/netmem" run $c sgcl $n $RUNS 2>/dev/null
        case $c in imap_auth|smtp_ehlo|mqtt_idle|mqtt_sub) continue;; esac
        want go && capped "$T/netmem" run $c go $n $RUNS 2>/dev/null
    done
done
fi

if case_ pop3; then
KEY=ns/op
echo "# net::pop3: pop3|case|variant|ns per operation, both clients against the module's server (bench_pop3 server: INBOX of 1000 messages of 4 KB), and Go's client against each server (pop3_server_*); Go's standard library has no POP3: its side is a minimal client and server by hand from RFC 1939 (pop3_login: a session per operation, the connection, USER and PASS, LIST and UIDL, QUIT; pop3_noop: NOOP there and back; pop3_list: LIST and UIDL, per message; pop3_retr: RETR in turn, per message; pop3_retr_batch: 1000 RETRs at once, per message)"
"$BIN/bench_pop3" server > "$T/pop3_server.out" & POPS=$!
"$T/pop3" serve > "$T/pop3_go.out" & POPG=$!
for i in $(seq 1 100); do grep -q port "$T/pop3_server.out" 2>/dev/null && grep -q port "$T/pop3_go.out" 2>/dev/null && break; sleep 0.05; done
POPA="127.0.0.1:$(awk '/port/{print $2}' "$T/pop3_server.out")"
POPGA="127.0.0.1:$(awk '/port/{print $2}' "$T/pop3_go.out")"
export SGCL_POP3_SERVER="$POPA"
for c in pop3_login pop3_noop pop3_list pop3_retr pop3_retr_batch; do
    want sgcl && { run "$BIN/bench_pop3" $c sgcl; echo "pop3|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/pop3" $c "$POPA"; echo "pop3|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
for c in pop3_retr pop3_retr_batch; do
    want sgcl && { run "$T/pop3" $c "$POPA"; echo "pop3|pop3_server_${c#pop3_}|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/pop3" $c "$POPGA"; echo "pop3|pop3_server_${c#pop3_}|go|$(field ns/op)|rss=${RSS}MB"; }
done
kill $POPS $POPG 2>/dev/null
fi

if case_ ldap; then
KEY=ns/op
echo "# net::ldap: ldap|case|variant|ns per operation, both clients against a minimal server of bench_ldap's (a bind answered, a search answered with 100 entries of 8 attributes); Go's standard library has no LDAP: its side is a minimal client by hand from RFC 4511 over encoding/asn1 (ldap_bind: a simple bind there and back; ldap_search: per entry read; ldap_filter: a filter of 5 terms into BER, Go's written by hand without a parser; ldap_get, ldap_get_kept: entry::get of the last of 8 attributes by a literal and by a kept string, Go's a loop of strings.EqualFold; ldap_rawbind: diagnostic, the bind's bytes over a raw connection without a client, what the round trip costs)"
"$BIN/bench_ldap" server > "$T/ldap_server.out" & LDAPS=$!
for i in $(seq 1 100); do grep -q port "$T/ldap_server.out" 2>/dev/null && break; sleep 0.05; done
LDAPA="127.0.0.1:$(awk '/port/{print $2}' "$T/ldap_server.out")"
for c in ldap_bind ldap_search ldap_rawbind; do
    want sgcl && { run "$BIN/bench_ldap" $c sgcl "$LDAPA"; echo "ldap|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    [ $c != ldap_rawbind ] && want go && { run "$T/ldap" $c "$LDAPA"; echo "ldap|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
want sgcl && { run "$BIN/bench_ldap" ldap_filter sgcl; echo "ldap|ldap_filter|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want go && { run "$T/ldap" ldap_filter; echo "ldap|ldap_filter|go|$(field ns/op)|rss=${RSS}MB"; }
for c in ldap_get ldap_get_kept; do
    want sgcl && { run "$BIN/bench_ldap" $c sgcl; echo "ldap|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
want go && { run "$T/ldap" ldap_get; echo "ldap|ldap_get|go|$(field ns/op)|rss=${RSS}MB"; }
kill $LDAPS 2>/dev/null
fi

if case_ amqp; then
KEY=ns/op
echo "# net::amqp: amqp|case|variant|ns per operation, both clients against a minimal broker of bench_amqp's; Go's standard library has no AMQP: its side is a minimal client by hand from the specification, each operation written to the connection at once (amqp_publish: 64 B a message, then a declaration as the point they all arrived; amqp_confirm: publisher confirms, each waited for; amqp_consume: deliveries the broker streams, each acked; amqp_get: basic.get there and back, a body of 64 B; amqp_get_64k: the same, a body of 64 KiB; amqp_confirm_many: confirmed publications from 64 tasks at once over 8 channels of one connection, amqp_confirm_conns: the same over 8 connections, per publication, no Go side: the confirms' bookkeeping and their deadlines' watch under many threads, DESIGN 1427; amqp_get_reader, amqp_confirm_reader: Go only, amqp_get and amqp_confirm in the structure of the module's client, a reader goroutine handing each answer to the caller over a channel, DESIGN 1432)"
"$BIN/bench_amqp" server > "$T/amqp_server.out" & AMQPS=$!
for i in $(seq 1 100); do grep -q port "$T/amqp_server.out" 2>/dev/null && break; sleep 0.05; done
AMQPA="127.0.0.1:$(awk '/port/{print $2}' "$T/amqp_server.out")"
for c in amqp_publish amqp_confirm amqp_consume amqp_get amqp_get_64k amqp_confirm_many amqp_confirm_conns; do
    want sgcl && { run "$BIN/bench_amqp" $c sgcl "$AMQPA"; echo "amqp|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    case $c in amqp_confirm_many|amqp_confirm_conns) continue ;; esac   # no Go side (DESIGN 1427)
    want go && { run "$T/amqp" $c "$AMQPA"; echo "amqp|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
export SGCL_AMQP_SERVER="$AMQPA"
for c in amqp_get_reader amqp_confirm_reader; do   # Go in the client's structure: benchmarks/go/net/reader.go (DESIGN 1432)
    want go && { run "$T/net" $c; echo "amqp|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
kill $AMQPS 2>/dev/null
fi

if case_ nats; then
KEY=ns/op
echo "# net::nats: nats|case|variant|ns per operation, both clients against a minimal server of bench_nats's; Go's standard library has no NATS: its side is a minimal client by hand from the protocol's documentation, each operation written at once (nats_publish: 64 B a message, then PING and PONG; nats_pubsub: 64 B from one connection to a subscriber on another, per message received; nats_request: a request and its reply through a responder on another connection; nats_swing: 100 clients at once, rounds of 8 publications of 64 KiB and a flush each, per publication: the counted outboxes growing and coming back, no Go side; nats_request_many: requests from 64 tasks at once on one client, 8 responders on another, nats_request_conns: the same from 8 clients, per request, no Go side: the requests' bookkeeping and their deadlines' watch under many threads, DESIGN 1427; nats_request_reader: Go only, nats_request in the structure of the module's client, a reader goroutine handing each reply to the caller over a channel, DESIGN 1432)"
"$BIN/bench_nats" server > "$T/nats_server.out" & NATSS=$!
for i in $(seq 1 100); do grep -q port "$T/nats_server.out" 2>/dev/null && break; sleep 0.05; done
NATSA="127.0.0.1:$(awk '/port/{print $2}' "$T/nats_server.out")"
for c in nats_publish nats_pubsub nats_request nats_swing nats_request_many nats_request_conns; do
    want sgcl && { run "$BIN/bench_nats" $c sgcl "$NATSA"; echo "nats|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    case $c in nats_swing|nats_request_many|nats_request_conns) continue ;; esac   # no Go side: the counted outboxes' swing (DESIGN 1413), many tasks (DESIGN 1427)
    want go && { run "$T/nats" $c "$NATSA"; echo "nats|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
export SGCL_NATS_SERVER="$NATSA"
want go && { run "$T/net" nats_request_reader; echo "nats|nats_request_reader|go|$(field ns/op)|rss=${RSS}MB"; }   # Go in the client's structure: benchmarks/go/net/reader.go (DESIGN 1432)
kill $NATSS 2>/dev/null
fi

if case_ simnet; then
KEY=ns/op
echo "# net::simulated_network: simnet|case|variant|ns per operation, a connection of the simulated network with no delay between two hosts, both ends tasks, against Go's net.Pipe (a rendezvous in memory, the nearest the standard library has) (pingpong: 64 B there and back, per round trip; stream: 1 GB one way, 32 KB writes, per byte; pipe_pingpong: the pingpong over connection::in_memory, the module's net.Pipe, Go's pingpong beside it; pipe_stream: the stream over connection::in_memory, Go's stream beside it, net.Pipe one way, its twin (stream over the simulated network buffers and copies each write twice, not like for like); udp: a datagram of 64 B sent and received, per datagram, no Go side; lines: 1 000 000 lines of 64 B one way over the simulated network, read by async_read_line, per line, against bufio.Reader's ReadString over net.Pipe, not like for like as stream; pipe_lines: the lines over connection::in_memory, Go's lines beside it, net.Pipe one way, its twin)"
for c in pingpong stream pipe_pingpong pipe_stream; do
    want sgcl && { run "$BIN/bench_simnet" $c sgcl; echo "simnet|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    gc=${c#pipe_}
    want go && { run "$T/simnet" $gc; echo "simnet|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
want sgcl && { run "$BIN/bench_simnet" udp sgcl; echo "simnet|udp|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want sgcl && { run "$BIN/bench_simnet" lines sgcl; echo "simnet|lines|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want go && { run "$T/simnet" lines; echo "simnet|lines|go|$(field ns/op)|rss=${RSS}MB"; }
want sgcl && { run "$BIN/bench_simnet" pipe_lines sgcl; echo "simnet|pipe_lines|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want go && { run "$T/simnet" lines; echo "simnet|pipe_lines|go|$(field ns/op)|rss=${RSS}MB"; }
fi

if case_ grpc; then
KEY=ns/op
echo "# net::grpc: grpc|case|variant|ns per operation, each side's channel against its own server in one process, h2c on the loopback, one connection; the Go side is grpc-go, a program of a scratch module (never in the repository) named by SGCL_GRPC_GO_BENCH, none without it (unary: 64 B there and back, one call after another; unary_par: the same from 64 callers; stream: messages of 64 B the server streams, per message; bidi: 64 B there and back on one bidirectional call; unary_large: 1 MB up, 16 B back, per call; unary_creds: the unary call with a bearer token from the channel's credentials hook before each call; grpc_metadata, grpc_metadata_kept: a metadata of three entries, add, set and add_binary of 16 bytes, by literal and by kept keys, no network, per metadata; Go's the same into a metadata.MD, the bytes as unpadded base64, the work add_binary does)"
for c in unary unary_par stream bidi unary_large unary_creds grpc_metadata grpc_metadata_kept; do
    want sgcl && { run "$BIN/bench_grpc" $c sgcl; echo "grpc|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && [ -x "${SGCL_GRPC_GO_BENCH:-}" ] && { run "$SGCL_GRPC_GO_BENCH" $c; echo "grpc|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ jsonrpc; then
KEY=ns/op
echo "# net::jsonrpc: jsonrpc|case|variant|ns per operation, each side's client against its own server over TCP: the module's peers (one JSON a line) and Go's net/rpc/jsonrpc (JSON-RPC 1.0, a stream of JSON values) (jsonrpc_call: one call at a time; jsonrpc_parallel: 64 callers over one connection; jsonrpc_handle: a request's text into the response's text, no network: the module's methods against encoding/json by hand; jsonrpc_batch: batches of 1 000 calls over HTTP to an http::server of the same process, per call, no Go side: net/rpc/jsonrpc has no batch)"
"$BIN/bench_jsonrpc" server > "$T/jsonrpc_server.out" & JRS=$!
"$T/jsonrpc" serve > "$T/jsonrpc_go.out" & JRG=$!
for i in $(seq 1 100); do grep -q port "$T/jsonrpc_server.out" 2>/dev/null && grep -q port "$T/jsonrpc_go.out" 2>/dev/null && break; sleep 0.05; done
JRA="127.0.0.1:$(awk '/port/{print $2}' "$T/jsonrpc_server.out")"
JRGA="127.0.0.1:$(awk '/port/{print $2}' "$T/jsonrpc_go.out")"
for c in jsonrpc_call jsonrpc_parallel; do
    want sgcl && { run "$BIN/bench_jsonrpc" $c sgcl "$JRA"; echo "jsonrpc|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/jsonrpc" $c "$JRGA"; echo "jsonrpc|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
want sgcl && { run "$BIN/bench_jsonrpc" jsonrpc_handle sgcl; echo "jsonrpc|jsonrpc_handle|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want sgcl && { run "$BIN/bench_jsonrpc" jsonrpc_batch sgcl; echo "jsonrpc|jsonrpc_batch|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want go && { run "$T/jsonrpc" jsonrpc_handle; echo "jsonrpc|jsonrpc_handle|go|$(field ns/op)|rss=${RSS}MB"; }
kill $JRS $JRG 2>/dev/null
fi

if case_ ntp; then
KEY=ns/op
echo "# net::ntp and net::ping: ntp|case|variant|ns per operation, against bench_ntp's SNTP server on the loopback; Go's standard library has no NTP client: its side is a minimal one by hand over net.UDPConn (ntp_query: a query and its answer, a socket a query; udp_roundtrip: the reference, 48 bytes there and back over one socket; ping_loopback: an ICMP echo to 127.0.0.1, no Go side: Go needs x/net/icmp)"
"$BIN/bench_ntp" server > "$T/ntp_server.out" & NTPS=$!
for i in $(seq 1 100); do grep -q port "$T/ntp_server.out" 2>/dev/null && break; sleep 0.05; done
NTPA="127.0.0.1:$(awk '/port/{print $2}' "$T/ntp_server.out")"
for c in ntp_query udp_roundtrip; do
    want sgcl && { run "$BIN/bench_ntp" $c sgcl "$NTPA"; echo "ntp|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/ntp" $c "$NTPA"; echo "ntp|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
want sgcl && { run "$BIN/bench_ntp" ping_loopback sgcl; echo "ntp|ping_loopback|sgcl|$(field ns/op)|rss=${RSS}MB"; }
kill $NTPS 2>/dev/null
# ntp_serve: the servers compared, Go's minimal client of ntp_query against the module's net::ntp::server
# (sgcl) and against Go's minimal server by hand (go)
"$BIN/bench_ntp" module_server > "$T/ntp_module.out" & NTPM=$!
"$T/ntp" server > "$T/ntp_go.out" & NTPG=$!
for i in $(seq 1 100); do grep -q port "$T/ntp_module.out" 2>/dev/null && grep -q port "$T/ntp_go.out" 2>/dev/null && break; sleep 0.05; done
want sgcl && { run "$T/ntp" ntp_query "127.0.0.1:$(awk '/port/{print $2}' "$T/ntp_module.out")"; echo "ntp|ntp_serve|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want go && { run "$T/ntp" ntp_query "127.0.0.1:$(awk '/port/{print $2}' "$T/ntp_go.out")"; echo "ntp|ntp_serve|go|$(field ns/op)|rss=${RSS}MB"; }
kill $NTPM $NTPG 2>/dev/null
fi

if case_ webdav; then
KEY=ns/op
echo "# net::webdav: webdav|case|variant|ns per request, each side's client against its own server of a directory on the loopback, one kept connection; Go's standard library has no WebDAV: its side is net/http's server (http.FileServer for GET, PUT and PROPFIND by hand, encoding/xml) and client (webdav_get: GET of 64 KB; webdav_put: PUT of 64 KB; webdav_propfind: PROPFIND Depth 1 of 100 files, read into resources)"
for side in sgcl go; do
    mkdir -p "$T/dav_$side/many"
    head -c 65536 /dev/zero > "$T/dav_$side/data.bin"
    for i in $(seq 1 100); do printf 'file %d' $i > "$T/dav_$side/many/f$i.txt"; done
done
"$BIN/bench_webdav" server "$T/dav_sgcl" > "$T/webdav_server.out" & DAVS=$!
"$T/webdav" serve "$T/dav_go" > "$T/webdav_go.out" & DAVG=$!
for i in $(seq 1 100); do grep -q port "$T/webdav_server.out" 2>/dev/null && grep -q port "$T/webdav_go.out" 2>/dev/null && break; sleep 0.05; done
DAVA="127.0.0.1:$(awk '/port/{print $2}' "$T/webdav_server.out")"
DAVGA="127.0.0.1:$(awk '/port/{print $2}' "$T/webdav_go.out")"
for c in webdav_get webdav_put webdav_propfind; do
    want sgcl && { run "$BIN/bench_webdav" $c sgcl "$DAVA"; echo "webdav|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/webdav" $c "$DAVGA"; echo "webdav|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
kill $DAVS $DAVG 2>/dev/null
# the lock table (DESIGN 1003): 1000 locks taken from one client (the module's server with a share of 65536), then a
# LOCK and UNLOCK pair and a PUT of 16 bytes; Go's side is x/net's server (benchmarks/go/xwebdav, its locks in memory,
# built from the module cache) with the Go client's same requests
echo "# net::webdav locks: webdav|case|variant|ns per request with 1000 locks held (webdav_lock: LOCK and UNLOCK; webdav_put_small: PUT of 16 bytes); Go: golang.org/x/net/webdav's server"
mkdir -p "$T/xwebdav_mod" && cp benchmarks/go/xwebdav/main.go "$T/xwebdav_mod/" && printf 'module xwebdavbench\ngo 1.26\nrequire golang.org/x/net v0.61.0\n' > "$T/xwebdav_mod/go.mod"
(cd "$T/xwebdav_mod" && GOFLAGS=-mod=mod GOPROXY=off GOSUMDB=off go build -o "$T/xwebdav" .) || echo "# webdav locks: golang.org/x/net v0.61.0 is not in the module cache: no Go side"
for side in sgcl go; do mkdir -p "$T/davlk_$side/held"; done
"$BIN/bench_webdav" server "$T/davlk_sgcl" 65536 > "$T/webdav_lk_server.out" & DAVS=$!
[ -x "$T/xwebdav" ] && { "$T/xwebdav" serve "$T/davlk_go" > "$T/webdav_lk_go.out" & DAVG=$!; }
for i in $(seq 1 100); do grep -q port "$T/webdav_lk_server.out" 2>/dev/null && { [ ! -x "$T/xwebdav" ] || grep -q port "$T/webdav_lk_go.out" 2>/dev/null; } && break; sleep 0.05; done
DAVA="127.0.0.1:$(awk '/port/{print $2}' "$T/webdav_lk_server.out")"
"$BIN/bench_webdav" webdav_fill sgcl "$DAVA" 1000 > /dev/null
[ -x "$T/xwebdav" ] && { DAVGA="127.0.0.1:$(awk '/port/{print $2}' "$T/webdav_lk_go.out")"; "$T/webdav" webdav_fill "$DAVGA" 1000 > /dev/null; }
for c in webdav_lock webdav_put_small; do
    want sgcl && { run "$BIN/bench_webdav" $c sgcl "$DAVA"; echo "webdav|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    [ -x "$T/xwebdav" ] && want go && { run "$T/webdav" $c "$DAVGA"; echo "webdav|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
kill $DAVS $DAVG 2>/dev/null
fi

if case_ s3; then
KEY=ns/op
echo "# net::s3 and net::sigv4: s3|case|storage|variant|ns per request, each side's client against its own server on the loopback, one kept connection; Go's standard library has no S3: its side is net/http's server and client with SigV4 by hand (crypto/hmac, crypto/sha256), objects in a map (mem) or in files synced and renamed with a JSON description beside each (dir), as the module's server keeps them (s3_put_1k, s3_put_1m, s3_put_16m: PUT, the module's client sending CRC32 (async_put of a slice); s3_put_1k_sync, s3_put_16m_sync: the synchronous put of a span, one copy; s3_put_1k_nosum: PUT with no checksum, as Go's side; s3_get_1k, s3_get_1m: GET read whole; s3_head; s3_list: ListObjectsV2 of 100 objects read; s3_bucket: CreateBucket and DeleteBucket of an empty bucket, per pair (no Go side: its server keeps no buckets); sigv4_sign: a GET request signed, in process; sigv4_sign_token: the same with a session token; s3_put_1k_sse_c: PUT of 1 KB with an SSE-C key, its base64 a secret field (no Go side: its server has no SSE))"
for store in mem dir; do
    for side in sgcl go; do
        if [ $store = mem ]; then arg=-; else arg="$T/s3_${side}_dir"; mkdir -p "$arg"; fi
        if [ $side = sgcl ]; then "$BIN/bench_s3" server "$arg" > "$T/s3_${side}_$store.out" &
        else "$T/s3" serve "$arg" > "$T/s3_${side}_$store.out" & fi
        eval "S3P_${side}=\$!"
    done
    for i in $(seq 1 100); do grep -q port "$T/s3_sgcl_$store.out" 2>/dev/null && grep -q port "$T/s3_go_$store.out" 2>/dev/null && break; sleep 0.05; done
    S3A="127.0.0.1:$(awk '/port/{print $2}' "$T/s3_sgcl_$store.out")"
    S3GA="127.0.0.1:$(awk '/port/{print $2}' "$T/s3_go_$store.out")"
    for c in s3_put_1k s3_put_1k_nosum s3_put_1k_sse_c s3_put_1m s3_put_16m s3_put_1k_sync s3_put_16m_sync s3_get_1k s3_get_1m s3_head s3_list s3_bucket; do
        n=""   # a PUT into files waits for two full syncs (milliseconds): fewer of them
        if [ $store = dir ]; then case $c in s3_put_*) n=100;; esac; fi
        want sgcl && { run "$BIN/bench_s3" $c sgcl "$S3A" $n; echo "s3|$c|$store|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        [ $c = s3_bucket ] && continue   # no Go side
        [ $c = s3_put_1k_sse_c ] && continue   # no Go side: its server has no SSE
        # Go's side sends no checksum in either PUT of 1 KB: the same program for both
        g=${c%_nosum}; g=${g%_sync}   # Go's side has one form: the same program for the sync and async cases
        want go && { run "$T/s3" $g "$S3GA" $n; echo "s3|$c|$store|go|$(field ns/op)|rss=${RSS}MB"; }
    done
    kill $S3P_sgcl $S3P_go 2>/dev/null
done
for c in sigv4_sign sigv4_sign_token; do
    want sgcl && { run "$BIN/bench_s3" $c sgcl -; echo "s3|$c|-|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/s3" $c -; echo "s3|$c|-|go|$(field ns/op)|rss=${RSS}MB"; }
done
# presign_get from literals and from kept strings: no Go side (no presign in Go's standard library)
for c in presign_get_literal presign_get_kept; do
    want sgcl && { run "$BIN/bench_s3" $c sgcl -; echo "s3|$c|-|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ mqtt; then
KEY=ns/op
echo "# net::mqtt: mqtt|case|variant|ns per message, the module's client through its broker to another of its clients on the loopback (mqtt_qos0, mqtt_qos1, mqtt_qos2: 64 bytes, one publication at a time; mqtt_qos1_par: 64 in flight; mqtt_4k: 4 KB at QoS 0; mqtt_fanout: QoS 0 to 16 subscribers, per delivery; mqtt_retained: retained messages at QoS 1 over 500 topics in turn, each waiting for its PUBACK, the broker's retain path with its client's share, max_retained_per_address 1000 (the broker has no authenticate); mqtt_message, mqtt_message_kept: a message made of a literal and of a kept payload of 64 bytes, no network). No Go side: Go's standard library has no MQTT, and no other broker is installed here; the numbers are compared with earlier runs of this program"
for c in mqtt_qos0 mqtt_qos1 mqtt_qos2 mqtt_qos1_par mqtt_4k mqtt_fanout mqtt_retained mqtt_message mqtt_message_kept; do
    want sgcl && { run "$BIN/bench_mqtt" $c sgcl; echo "mqtt|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ mail; then
KEY=ns/op
echo "# encoding::email and net::smtp: mail|case|variant|ns per operation (mime_build: a message of a text of 2 KB, an HTML of 4 KB and an attachment of 1 MB written, per message; mime_parse: that message parsed, its text, HTML and attachment decoded, per message; parse_short, parse_short_ctext: a message of 280 bytes parsed from a kept string or a const char*, per message (Go: mail.ReadMessage and the body read); header_literal, header_kept: header(\"Subject\") of it by a literal or a kept name, per lookup (Go: Header.Get); smtp_client: messages of 4 KB over one session to one minimal Go server on the loopback, our client against net/smtp's, per message; smtp_login: a session per operation to that server (the connection, AUTH PLAIN, one message of 4 KB, QUIT), our client against net/smtp's with PlainAuth, per session; tls_rpt_add: sessions of N distinct policy domains added to a recorder with its default bound, per session (no Go side: no TLS-RPT in Go's standard library or golang.org/x); smtp_ext_literal, smtp_ext_kept: has(\"8BITMIME\") of that session by a literal or a kept name, per lookup (Go: smtp.Client.Extension); smtp_server: the same messages from net/smtp's client, our server against a minimal Go server, per message; smtp_accept: connections in turn to a server in the same process, each the greeting, QUIT and its 221, the end read, our server and client against a minimal Go server and client, per connection)"
for c in mime_build mime_parse parse_short parse_short_ctext header_literal header_kept; do
    want sgcl && { run "$BIN/bench_mail" $c sgcl; echo "mail|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/mail" $c; echo "mail|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
for n in 1000 100000; do
    want sgcl && { run "$BIN/bench_mail" tls_rpt_add sgcl $n; echo "mail|tls_rpt_add-$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
# smtp_client: one minimal Go server for both clients
"$T/mail" smtp_serve > "$T/mail_server.out" & MAILG=$!
for i in $(seq 1 100); do grep -q port "$T/mail_server.out" 2>/dev/null && break; sleep 0.05; done
MAILA="127.0.0.1:$(awk '/port/{print $2}' "$T/mail_server.out")"
want sgcl && { run "$BIN/bench_mail" smtp_client sgcl "$MAILA"; echo "mail|smtp_client|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want go && { run "$T/mail" smtp_client "$MAILA"; echo "mail|smtp_client|go|$(field ns/op)|rss=${RSS}MB"; }
# smtp_login: a session per operation (connection, AUTH PLAIN, one message, QUIT) with the same Go server
want sgcl && { run "$BIN/bench_mail" smtp_login sgcl "$MAILA"; echo "mail|smtp_login|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want go && { run "$T/mail" smtp_login "$MAILA"; echo "mail|smtp_login|go|$(field ns/op)|rss=${RSS}MB"; }
# smtp_ext_literal, smtp_ext_kept: an extension looked up in one session with the same Go server
for c in smtp_ext_literal smtp_ext_kept; do
    want sgcl && { run "$BIN/bench_mail" $c sgcl "$MAILA"; echo "mail|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/mail" $c "$MAILA"; echo "mail|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
# smtp_accept: a connection per operation (the greeting, QUIT, the end) to a server of each side in its own process
want sgcl && { run "$BIN/bench_mail" smtp_accept sgcl; echo "mail|smtp_accept|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want go && { run "$T/mail" smtp_accept; echo "mail|smtp_accept|go|$(field ns/op)|rss=${RSS}MB"; }
# smtp_server: net/smtp's client feeds each side's server
"$BIN/bench_mail" smtp_serve sgcl > "$T/mail_sgcl.out" & MAILS=$!
for i in $(seq 1 100); do grep -q port "$T/mail_sgcl.out" 2>/dev/null && break; sleep 0.05; done
want sgcl && { run "$T/mail" smtp_send "127.0.0.1:$(awk '/port/{print $2}' "$T/mail_sgcl.out")"; echo "mail|smtp_server|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want go && { run "$T/mail" smtp_send "$MAILA"; echo "mail|smtp_server|go|$(field ns/op)|rss=${RSS}MB"; }
kill $MAILG $MAILS 2>/dev/null
echo "# net::dkim: mail|case|variant|ns per operation, a message of 4 KB (dkim_sign_rsa, dkim_sign_ed25519: signed relaxed/relaxed, per message; dkim_verify_rsa, dkim_verify_ed25519: its signature checked with the key given, no DNS, per message; dkim_body: a body of 1 MB canonicalized relaxed into SHA-256, per body); Go has no DKIM in its standard library or golang.org/x: its side is a minimal signer and verifier by hand (benchmarks/go/mailauth), crypto/rsa and crypto/ed25519"
for c in dkim_sign_rsa dkim_sign_ed25519 dkim_verify_rsa dkim_verify_ed25519 dkim_body; do
    want sgcl && { run "$BIN/bench_mail" $c sgcl; echo "mail|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/mailauth" $c; echo "mail|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ acme; then
KEY=ns/op
echo "# the ACME client: acme|case|variant|ns per operation (acme_order: a full order of one name against one acme::test_server for both clients, newOrder to the chain downloaded, a P-256 key and CSR made, per order; acme_jws: one request's JWS, ES256, per request; acme_keyauth_ctext, acme_keyauth_kept: a token's key authorization from a literal or a kept string, per call; Go: golang.org/x/crypto/acme v0.31.0, a module of its own built from the module cache)"
# the Go side's module file, written when missing (go.mod and go.sum are not kept in the tree)
[ -f benchmarks/go/acme/go.mod ] || printf 'module acmebench\n\ngo 1.23\n\nrequire golang.org/x/crypto v0.31.0\n' > benchmarks/go/acme/go.mod
GO_ACME=1
(cd benchmarks/go/acme && GOFLAGS="${GOFLAGS:--mod=mod}" GOPROXY="${GOPROXY:-off}" GOSUMDB="${GOSUMDB:-off}" go build -o "$T/acme" .) || GO_ACME=
# one server for both clients: its directory URL in SGCL_ACME_DIRECTORY
mkfifo "$T/acme_in"
"$BIN/bench_net" acme_server sgcl < "$T/acme_in" > "$T/acme_server.out" & ACME_SERVER=$!
exec 3> "$T/acme_in"
for i in $(seq 1 100); do grep -q directory "$T/acme_server.out" 2>/dev/null && break; sleep 0.05; done
export SGCL_ACME_DIRECTORY="$(awk '/directory/{print $2}' "$T/acme_server.out")"
for c in acme_order acme_jws acme_keyauth_ctext acme_keyauth_kept; do
    want sgcl && { run "$BIN/bench_net" $c sgcl; echo "acme|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && [ -n "$GO_ACME" ] && { run "$T/acme" $c; echo "acme|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
exec 3>&-
# the server ends at the end of its input; one that does not within the cap is a TIMEOUT line and is killed
for i in $(seq 1 $((CAP * 20))); do kill -0 $ACME_SERVER 2>/dev/null || break; sleep 0.05; done
kill -0 $ACME_SERVER 2>/dev/null && { echo "TIMEOUT|$BIN/bench_net acme_server sgcl|cap=${CAP}s|rss=$(ps -o rss= -p $ACME_SERVER | awk '{printf "%.0f", $1/1024}')MB"; kill $ACME_SERVER 2>/dev/null; }
wait $ACME_SERVER 2>/dev/null || true
fi

if case_ json; then
KEY=ns/op
echo "# the encoding module's JSON and CSV: json|op|corpus|variant|ns per operation|MB/s (Go: encoding/json/v2, jsontext, encoding/csv; the corpora of nativejson-benchmark in ~/Programming/oracles/nativejson; small: a document of 100 bytes, where making the reader shows; load and save: a file in TMPDIR; fields: twitter's statuses read with fallbacks; walk: every value of the tree read; tokenwrite: the typed records written token by token, Go: jsontext.Encoder; typedmap: 10 000 objects of 8 keys read as maps, Go: Unmarshal into []map[string]int64; typedmixed: 10 000 records of a set, a map and a vector of pointers, Go: Unmarshal into structs, the set a slice; qpencode and qpdecode: 1024 KiB of text in quoted-printable in pieces of 8 KiB, Go: mime/quotedprintable)"
for c in "parse twitter" "parse citm_catalog" "parse canada" "write twitter" "pretty twitter" "tokens twitter" "tokens small" "skip twitter" "tokens strings" "typed twitter" "typedmap 10000" "typedmixed 10000" "stringify twitter" "csv 10000" "csvtyped 10000" "csvwrite 10000" "tokenwrite 10000" "csvstream 10000" "load twitter" "save twitter" "stream twitter" "stream small" "fields twitter" "walk twitter" "walk citm_catalog" "walk canada" "qpencode 1024" "qpdecode 1024"; do read -r op arg <<< "$c"
    want sgcl && { run "$BIN/bench_json" sgcl $op $arg; echo "json|$op|$arg|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    want go && { run "$T/json" $op $arg; echo "json|$op|$arg|go|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
# the typed walks deep (DESIGN 1480): a link of 250 records, each in the list of the one above it, read from text, written and read from its document (asdeep: no reference, Go reads no document); json|op|records|variant|ns per operation|MB/s
for c in "typeddeep 250" "stringifydeep 250" "asdeep 250"; do read -r op arg <<< "$c"
    want sgcl && { run "$BIN/bench_json" sgcl $op $arg; echo "json|$op|$arg|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    if [ "$op" != asdeep ]; then want go && { run "$T/json" $op $arg; echo "json|$op|$arg|go|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }; fi
done
# a hash map written sorted, its entries inside its own iteration, records of plain members alone (stringifyrows), and sequences of typed records read below the walk's first 32 levels (DESIGN 1507): stringifymap: a hash map of n entries, its keys sorted (Go: Marshal with Deterministic(true)); stringifymapcode: the same, keys of a type whose text is its own to_text (Go: keys with MarshalText); typedseq: a link of 20 records behind pointers, the innermost holding 1000 records in a vector, a deque or a list, or pointers to them in a vector of the library or of the program (Go: a slice for each); json|op|corpus|variant|ns per operation|MB/s
for c in "stringifymap 8" "stringifymap 1000" "stringifymapcode 8" "stringifymapcode 1000" "stringifyrows 10000" "typedseq vector" "typedseq deque" "typedseq list" "typedseq ptrvector" "typedseq ownptr"; do read -r op arg <<< "$c"
    want sgcl && { run "$BIN/bench_json" sgcl $op $arg; echo "json|$op|$arg|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    want go && { run "$T/json" $op $arg; echo "json|$op|$arg|go|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
# a std::list of names or numbers written plainly and through a view's value form over its elements, the writer's copies made first (DESIGN 1564): stringifynames, stringifynumbers: n elements, no view; stringifynamesview, stringifynumbersview: the same through the value form (Go: elements with MarshalJSON); stringifypairs: n pairs of a name and a number by a view of the member alone, no copies (Go: [][2]any); json|op|n|variant|ns per operation|MB/s
for c in "stringifynames 16" "stringifynames 1000" "stringifynamesview 16" "stringifynamesview 1000" "stringifypairs 16" "stringifypairs 1000" "stringifynumbers 16" "stringifynumbers 1000" "stringifynumbersview 16" "stringifynumbersview 1000"; do read -r op arg <<< "$c"
    want sgcl && { run "$BIN/bench_json" sgcl $op $arg; echo "json|$op|$arg|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    want go && { run "$T/json" $op $arg; echo "json|$op|$arg|go|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
# the let-go loops (DESIGN 870, 1378, 1418): n holders, each let go of in the middle of its input; json|letgo|kind n|variant|ns per holder|collections|collector CPU s|peak
for c in "csvread 100" "csvwrite 100" "csvflushed 1000" "jsonread 200" "jsonwrite 100" "jsonflushed 1000" "jsondeep 100" "xmlread 100" "xmlwrite 100" "xmlflushed 1000" "xmldeep 100" "xmlattrs 100"; do read -r kind n <<< "$c"
    want sgcl && { run "$BIN/bench_json" sgcl letgo $kind $n; echo "json|letgo|$kind $n|sgcl|$(field ns/op)|cycles=$(field cycles)|gc_cpu=$(field gc_cpu_s)|rss=${RSS}MB"; }
    want go && { run "$T/json" letgo $kind $n; echo "json|letgo|$kind $n|go|$(field ns/op)|cycles=$(field cycles)|gc_cpu=$(field gc_cpu_s)|rss=${RSS}MB"; }
done
# no reference in Go's standard library: JSONC, JSON5, JSONPath, a stream with async_read alone
for c in "jsonc twitter" "json5 twitter" "jsoncstream twitter" "streamasync twitter" "streamasync long" "path twitter" "pathfilter twitter"; do read -r op arg <<< "$c"
    want sgcl && { run "$BIN/bench_json" sgcl $op $arg; echo "json|$op|$arg|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
fi

if case_ xml; then
KEY=ns/op
echo "# the encoding module's XML: xml|op|books|variant|ns per operation|MB/s (a catalog of 5000 books, 1.47 MB; Go: encoding/xml; tokenwrite: the catalog written token by token, Go: Encoder.EncodeToken)"
for op in tokens stream tree write tokenwrite typed typedwrite viewwrite viewrecswrite; do
    want sgcl && { run "$BIN/bench_xml" sgcl $op 5000; echo "xml|$op|5000|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    want go && { run "$T/xml" $op 5000; echo "xml|$op|5000|go|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
# a chain of 500 records one inside the other (the typed walks' frames below their first 32 levels); deepptrs and
# deepvalues nest through a vector of pointers and of records by value, deepvalueswrite writes the latter
for op in deepread deepwrite deepptrs deepvalues deepvalueswrite; do
    want sgcl && { run "$BIN/bench_xml" sgcl $op 500; echo "xml|$op|500|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    want go && { run "$T/xml" $op 500; echo "xml|$op|500|go|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
# no reference in Go's standard library: XPath, canonical XML (libxml2 measured by a scratch C program)
for op in xpath xpathid c14n exc_c14n; do
    want sgcl && { run "$BIN/bench_xml" sgcl $op 5000; echo "xml|$op|5000|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
# no reference in Go's standard library: a CDATA writer (cdatawrite: five lines of 40 bytes with LF ends; cdatacrwrite: CR LF ends, each CR written between two sections as &#xD;) and a comment writer that checks what a reader changes (commentwrite; Go's Encoder.EncodeToken checks nothing of it)
for op in cdatawrite cdatacrwrite commentwrite; do
    want sgcl && { run "$BIN/bench_xml" sgcl $op 5000; echo "xml|$op|5000|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
fi

if case_ compound_file; then
KEY=ns/op
echo "# the encoding module's compound file ([MS-CFB]): compound_file|op|streams|variant|ns per operation|MB/s (cfbopen: compound_file::read of a file compound_file_writer made once, then stream() of every stream; 50: 50 mini streams of 100 to 4000 bytes beside streams of 9000 and 200 000 bytes, 329 728 bytes; 0: the two regular streams alone, 212 480 bytes; no reference: Go's standard library has no compound file reader)"
for s in 50 0; do
    want sgcl && { run "$BIN/bench_compound_file" sgcl cfbopen $s; echo "compound_file|cfbopen|$s|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
fi

if case_ asn1; then
KEY=ns/op
echo "# the encoding module's ASN.1: asn1|op|variant|ns per operation|MB/s (a certificate's structure of 508 bytes; parse: every field read into a struct, marshal: the structure made and its DER, walk: every element visited; Go: encoding/asn1)"
for op in parse marshal walk; do
    want sgcl && { run "$BIN/bench_asn1" sgcl $op; echo "asn1|$op|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    want go && { run "$T/asn1" $op; echo "asn1|$op|go|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
fi

if case_ uuid; then
KEY=ns/op
echo "# the encoding module's UUID: uuid|op|variant|ns per operation (Go has none: benchmarks/go/uuid does google/uuid's work with the standard library, crypto/rand and hex)"
for op in v4 v7 v4_string parse; do
    want sgcl && { run "$BIN/bench_uuid" sgcl $op; echo "uuid|$op|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/uuid" $op; echo "uuid|$op|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ mime; then
KEY=ns/op
echo "# the encoding module's media types: mime|op|variant|ns per operation (Go: mime and http.DetectContentType; data_url has no reference, Go's standard library has no data: URL)"
for op in parse parse_2231 format extension sniff_html sniff_png sniff_text; do
    want sgcl && { run "$BIN/bench_mime" sgcl $op; echo "mime|$op|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/mime" $op; echo "mime|$op|go|$(field ns/op)|rss=${RSS}MB"; }
done
want sgcl && { run "$BIN/bench_mime" sgcl data_url 200000; echo "mime|data_url|sgcl|$(field ns/op)|rss=${RSS}MB"; }
fi

if case_ plist; then
KEY=ns/op
echo "# the encoding module's property lists: plist|op|records|variant|ns per document|MB/s (2000 records; no reference here: Go has no property lists, CoreFoundation is measured by a scratch C program)"
for op in parse_xml parse_binary write_xml write_binary; do
    want sgcl && { run "$BIN/bench_plist" sgcl $op 2000; echo "plist|$op|2000|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
for op in parse_xml parse_binary; do   # records 0: 511 dictionaries one inside another
    want sgcl && { run "$BIN/bench_plist" sgcl $op 0; echo "plist|$op|deep|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
fi

if case_ protobuf; then
KEY=ns/op
echo "# the encoding module's protobuf: protobuf|op|people|variant|ns per message|MB/s (a Book of 1000 Persons; no reference here: Go's standard library has no protobuf, Google's C++ library is measured by a scratch program)"
for op in encode decode to_json from_json; do
    want sgcl && { run "$BIN/bench_protobuf" sgcl $op 1000; echo "protobuf|$op|1000|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
# through a value form (package 1565): protobuf|forms_op|elements|sgcl|ns per message through the form|plain=ns through no view
KEY=enc_form_ns
for n in 16 1000; do
    want sgcl && { run "$BIN/bench_protobuf" sgcl forms $n 20000; for op in enc json dec fromjson; do echo "protobuf|forms_$op|$n|sgcl|$(field ${op}_form_ns)|plain=$(field ${op}_plain_ns)|rss=${RSS}MB"; done; }
done
# a merge into a repeated field that holds old elements (package 1565, round 2): protobuf|merge_case|elements|sgcl|ns per merge
KEY=plain_ns
for n in 16 1000; do
    want sgcl && { run "$BIN/bench_protobuf" sgcl merge $n 20000; for k in plain form strs; do echo "protobuf|merge_$k|$n|sgcl|$(field ${k}_ns)|rss=${RSS}MB"; done; }
done
# a merge into a repeated field of messages with no view (package 1565, round 3): protobuf|mergemsg_case|elements|sgcl|ns per merge
KEY=book_ns
for n in 16 1000; do
    c=2000; [ "$n" = 1000 ] && c=40
    want sgcl && { run "$BIN/bench_protobuf" sgcl mergemsg $n $c; for k in book lite; do echo "protobuf|mergemsg_$k|$n|sgcl|$(field ${k}_ns)|rss=${RSS}MB"; done; }
done
fi

if case_ avro; then
KEY=ns/op
echo "# the encoding module's avro: avro|op|shape|variant|ns per record|MB/s (1000 records, each a datum; batch: the 1000 as one datum; no reference here: Go's standard library has no Avro, fastavro is measured by a scratch program)"
for op in encode decode; do
    for shape in flat mixed batch chain places; do
        want sgcl && { run "$BIN/bench_avro" sgcl $op 1000 0 $shape; echo "avro|$op|$shape|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    done
done
# through a value form (package 1565): avro|forms_op|elements|sgcl|ns per record through the form|plain=ns through no view
KEY=enc_form_ns
for n in 16 1000; do
    want sgcl && { run "$BIN/bench_avro" sgcl forms $n 20000; for op in enc dec; do echo "avro|forms_$op|$n|sgcl|$(field ${op}_form_ns)|plain=$(field ${op}_plain_ns)|rss=${RSS}MB"; done; }
done
# a std list, a library map and a std map through a value form (package 1565, round 1): avro|formkinds_kind|elements|sgcl|ns per record through the form|plain=ns through no view
KEY=list_form_ns
for n in 16 1000; do
    want sgcl && { run "$BIN/bench_avro" sgcl formkinds $n 20000; for kind in list lib std; do echo "avro|formkinds_$kind|$n|sgcl|$(field ${kind}_form_ns)|plain=$(field ${kind}_plain_ns)|rss=${RSS}MB"; done; }
done
# a range of the program's own, numbers and records, beside a library vector and, numbers alone, a std::vector (DESIGN 1624: its begin() and end() each followed by the walk's test): avro|ownseq_what_kind|elements|sgcl|ns per record
KEY=seq_own_ns
for n in 16 1000; do
    want sgcl && { run "$BIN/bench_avro" sgcl ownseq $n 20000; for case in seq_lib seq_std seq_own rec_lib rec_own; do echo "avro|ownseq_$case|$n|sgcl|$(field ${case}_ns)|rss=${RSS}MB"; done; }
done
# a map of the program's own, its iterators pointers (own) or of its own (step), beside a library sorted_map and a std::map (DESIGN 1650): avro|ownmap_kind|entries|sgcl|ns per record
KEY=own_ns
for n in 16 1000; do
    want sgcl && { run "$BIN/bench_avro" sgcl ownmap $n 20000; for case in lib std own step; do echo "avro|ownmap_$case|$n|sgcl|$(field ${case}_ns)|rss=${RSS}MB"; done; }
done
fi

if case_ describe; then
KEY=ns/op
echo "# the encoding module's tools over describe and graphs in CBOR: describe|op|people|variant|ns per tree (a tree of 1011 people; Go: reflect.DeepEqual, encoding/gob for cbor_encode and cbor_decode; the rest has no reference)"
for op in equal hash debug_string clone diff diff_added diff_each validate cbor_encode cbor_decode; do
    want sgcl && { run "$BIN/bench_describe" sgcl $op 1000; echo "describe|$op|1000|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    case $op in equal|cbor_encode|cbor_decode) want go && { run "$T/describe" $op 1000; echo "describe|$op|1000|go|$(field ns/op)|rss=${RSS}MB"; };; esac
done
fi

if case_ describe; then
KEY=ns/op
echo "# the encoding module's tools over one container of records: describe|op_shape|people|variant|ns per value (lst, sset, hset, smap, hmap: a list, a sorted set, a hash set, a sorted map, a hash map of plain records; the list and the maps walked as the library walks plain values, the sets by the held form until core's mark C12, a set of records answering calls_program for its order and hash; op_getter: through a mapper whose getter of each element's id runs, the walks of the program's code, each node held (package 1560); no reference)"
for sh in lst sset hset smap hmap; do
    for op in hash equal debug_string clone diff validate cbor_encode hash_getter equal_getter debug_string_getter clone_getter diff_getter validate_getter cbor_encode_getter; do
        for n in 16 1000; do
            want sgcl && { run "$BIN/bench_describe" sgcl $op $n $(( 2000000 / n + 1 )) $sh; echo "describe|${op}_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        done
    done
done
fi

if case_ describe; then
KEY=ns/op
echo "# the encoding module's deep_equal over objects that lead back to one another: describe|op_shape|objects|variant|ns per call (links, round, whole: each object with a set of pointers to two others at random, to the next two, to all the others; linksd, roundd, wholed: against one of them whose last number differs; laps: a ring of pointers against one of an object more; leaves, leaves8: a tree of sets of four, of eight; DESIGN 1656; no reference)"
for sh in links linksd round roundd laps leaves leaves8; do
    for n in 100 1600; do
        want sgcl && { run "$BIN/bench_describe" sgcl equal $n $(( 400000 / n + 1 )) $sh; echo "describe|equal_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    done
done
for sh in whole wholed; do
    for n in 100 400; do
        want sgcl && { run "$BIN/bench_describe" sgcl equal $n $(( 1000000 / n / n + 1 )) $sh; echo "describe|equal_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    done
done
fi

if case_ describe; then
KEY=ns/op
echo "# the encoding module's diff_fields over two graphs of objects that differ, and validate where every record fails: describe|op_shape|objects|variant|ns per call (dchain: a chain each object of which differs; dapart: two random graphs; drings: rings of n and n + 1; dstar, dtext, dhub: one object against n, small, with a text of 100 000 characters, with n numbers; dnest: an object of n numbers in a ring of two against a chain of 2 n; setmet: a set n others are compared with; badvec, badchain: n failing records in a vector, objects in a chain; DESIGN 1657; no reference)"
for sh in dchain dapart drings dstar dtext dhub dnest; do
    for n in 400 1600; do
        want sgcl && { run "$BIN/bench_describe" sgcl diff $n 10 $sh; echo "describe|diff_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    done
done
for n in 400 1600; do
    want sgcl && { run "$BIN/bench_describe" sgcl equal $n 20 setmet; echo "describe|equal_setmet|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    for sh in badvec badchain; do
        want sgcl && { run "$BIN/bench_describe" sgcl validate $n 100 $sh; echo "describe|validate_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    done
done
fi

if case_ describe; then
KEY=ns/op
echo "# the encoding module's tools over two equal graphs of objects, with no view and where a getter of the call gives the pointers (op_getter): describe|op_shape|objects|variant|ns per call (loop: a ring of one pointer each; fork: a binary tree; leaves: a tree of sets of four, the getter giving a null pointer beside the set; DESIGN 1656; no reference)"
for sh in loop fork leaves; do
    for op in equal equal_getter diff diff_getter hash hash_getter; do
        for n in 1000 4000; do
            want sgcl && { run "$BIN/bench_describe" sgcl $op $n $(( 1000000 / n + 1 )) $sh; echo "describe|${op}_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        done
    done
done
echo "# the encoding module's diff_fields over two teams of one difference, each member with a pointer to a boss: describe|op_shape|members|variant|ns per call (staff: each his own boss, but the last two, who share one in the first value; bosses: one boss for all against ten equal ones; diff_getter: a getter giving beside each member an object it makes, with the pointer to his boss; diff_record: one giving a record of two numbers; DESIGN 1657; no reference)"
for sh in staff bosses; do
    for op in diff diff_getter diff_record; do
        for n in 20 1000; do
            want sgcl && { run "$BIN/bench_describe" sgcl $op $n $(( 2000000 / n + 1 )) $sh; echo "describe|${op}_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        done
    done
done
echo "# the encoding module's diff_fields and deep_equal over lists of a class with a virtual destructor, and of the same without one, read by a view that names the members by pointers, and over records that hold a map of the program's own without find: describe|op_shape|objects|variant|ns per call (vshared, pshared: one list of the length after the name against equal ones; vtexts, ptexts: lists against none; ownmaps, ownmapsn: three records or numbers to a map; valmaps, valmapsn: the iterator giving its entries by value; DESIGN 1657; no reference)"
for sh in vshared pshared; do
    want sgcl && { run "$BIN/bench_describe" sgcl diff 4 100000 ${sh}10; echo "describe|diff_${sh}10|4|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    for op in diff equal; do
        want sgcl && { run "$BIN/bench_describe" sgcl $op 50 400 ${sh}200; echo "describe|${op}_${sh}200|50|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    done
done
for sh in vtexts ptexts; do
    want sgcl && { run "$BIN/bench_describe" sgcl diff 10 40000 ${sh}4; echo "describe|diff_${sh}4|10|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want sgcl && { run "$BIN/bench_describe" sgcl diff 2000 100 ${sh}10; echo "describe|diff_${sh}10|2000|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
for sh in ownmaps valmaps ownmapsn valmapsn; do
    for op in diff equal; do
        want sgcl && { run "$BIN/bench_describe" sgcl $op 1000 500 $sh; echo "describe|${op}_$sh|1000|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    done
done
fi

if case_ describe; then
KEY=ns/op
echo "# the encoding module's deep_hash and deep_equal over hash maps whose key type and its text are the program's: describe|op_shape|records|variant|ns per call (keyed1: one map of that many entries; keyed3, keyed8: a vector of that many records with a map of three or of eight each; keyed3s, keyed8s: a hash set of them, deep_equal's elements found by their hashes; DESIGN 1656; no reference)"
want sgcl && { run "$BIN/bench_describe" sgcl hash 8000 1000 keyed1; echo "describe|hash_keyed1|8000|sgcl|$(field ns/op)|rss=${RSS}MB"; }
for sh in keyed3 keyed8; do
    want sgcl && { run "$BIN/bench_describe" sgcl hash 1000 2000 $sh; echo "describe|hash_$sh|1000|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want sgcl && { run "$BIN/bench_describe" sgcl equal 1000 1000 ${sh}s; echo "describe|equal_${sh}s|1000|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ describe; then
KEY=ns/op
echo "# the encoding module's tools over many small containers: describe|op_shape|records|variant|ns per value (nlst, nmap: a vector of that many records, each holding a list or a sorted map of one or two plain records, each container's walk decided apart (package 1560); no reference)"
for sh in nlst nmap; do
    for op in hash equal debug_string clone diff validate cbor_encode; do
        want sgcl && { run "$BIN/bench_describe" sgcl $op 1000 2001 $sh; echo "describe|${op}_$sh|1000|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    done
done
fi

if case_ describe; then
KEY=ns/op
echo "# the encoding module's tools over std's containers of strings: describe|op_shape|strings|variant|ns per value (stdlst, stdvec: a std::list or a std::vector of that many short strings; stdlstn, stdvecn: of names of 27 characters; debug_string by the default views, core's walk; op_form through a view of std::string whose value form, the program's code, gives its size: the list's strings copied first, the vector's read by index (package 1560, review O6); no reference)"
for sh in stdlst stdvec stdlstn stdvecn; do
    for op in debug_string debug_string_form diff_form equal_form hash_form; do
        for n in 16 1000; do
            want sgcl && { run "$BIN/bench_describe" sgcl $op $n $(( 2000000 / n + 1 )) $sh; echo "describe|${op}_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        done
    done
done
echo "# the tools over a range of the program's own and over a std::vector, the control: describe|op_shape|numbers|variant|ns per value (ownseq: a range of the program's own over a std::vector of that many numbers, walked by core's checked iteration, its begin() and end() each followed by the walk's test (DESIGN 1624); stdseq: a std::vector of them; no reference)"
for sh in ownseq stdseq; do
    for op in hash debug_string; do
        for n in 16 1000; do
            want sgcl && { run "$BIN/bench_describe" sgcl $op $n $(( 2000000 / n + 1 )) $sh; echo "describe|${op}_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        done
    done
done
echo "# debug_string and the writers over a sgcl::range of the program's iterator: describe|op_shape|elements|variant|ns per value (rannum: numbers, ranstr: short strings; op_plain and debug_string with no view, op_form through a view of std::string whose value form gives its size (DESIGN 1653); no reference)"
for case in debug_string:rannum json_plain:rannum cbor_plain:rannum debug_string:ranstr debug_string_form:ranstr diff_form:ranstr json_plain:ranstr json_form:ranstr cbor_plain:ranstr cbor_form:ranstr; do
    op=${case%:*}; sh=${case#*:}
    for n in 16 1000; do
        want sgcl && { run "$BIN/bench_describe" sgcl $op $n $(( 2000000 / n + 1 )) $sh; echo "describe|${op}_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    done
done
echo "# the tools over a map of the program's own, and over a std::map and a library sorted_map, the controls: describe|op_shape|entries|variant|ns per value (ownmap: its iterators pointers, ownstep: an iterator of its own, its begin(), end() and find each followed by the walk's test (DESIGN 1650), its steps by none (1651); stdmapn, libmapn; no reference)"
for sh in ownmap ownstep stdmapn libmapn; do
    for op in hash equal debug_string diff clone; do
        for n in 16 1000; do
            want sgcl && { run "$BIN/bench_describe" sgcl $op $n $(( 2000000 / n + 1 )) $sh; echo "describe|${op}_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        done
    done
done
echo "# deep_equal and diff_fields over a range of the program's own whose iterator gives its records of one number by value, against the same range giving references and a library vector: describe|op_shape|records|variant|ns per value (valseq: the walks that keep places keep the copies core makes of it (DESIGN 1624, round 2); refseq, libseq the controls; no reference)"
for sh in valseq refseq libseq; do
    for op in equal diff; do
        for n in 16 1000; do
            want sgcl && { run "$BIN/bench_describe" sgcl $op $n $(( 2000000 / n + 1 )) $sh; echo "describe|${op}_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        done
    done
done
echo "# the same tools over std maps and many small std lists, every string through a view of std::string of the call: describe|op_shape|n|variant|ns per value (stdmapp: a std::map of n short strings under the program's order, gathered in its own order since package 1567; stdmapc: a std::map of n pairs of short strings, each value copied before its parts are read; nstdlst: n records each holding a std::list of two short strings, each list decided; no reference)"
for sh in stdmapp stdmapc nstdlst; do
    for op in debug_string debug_string_form diff_form equal_form hash_form; do
        for n in 16 1000; do
            want sgcl && { run "$BIN/bench_describe" sgcl $op $n $(( 2000000 / n + 1 )) $sh; echo "describe|${op}_$sh|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        done
    done
done
fi

if case_ value_ops; then
KEY=ns/op
echo "# core's walks that keep an element across the program's code (DESIGN 1511): value_ops|op|n|variant|ns per walk (sorted, records) or per element (Go: a map's keys sorted, then each value read by its key; sync.Map.Range under writers on every core for the concurrent sets; the rest has no reference: each is measured against the form it replaces in the same program)"
for n in 16 1000 4096; do
    for op in sorted sorted_plain records records_plain; do
        want sgcl && { run "$BIN/bench_value_ops" sgcl $op $n; echo "value_ops|$op|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
        case $op in sorted|records) want go && { run "$T/value_ops" $op $n; echo "value_ops|$op|$n|go|$(field ns/op)|rss=${RSS}MB"; };; esac
    done
done
for op in held_list raw_list held_map raw_map append append_one push; do
    want sgcl && { run "$BIN/bench_value_ops" sgcl $op 100000; echo "value_ops|$op|100000|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
for op in concurrent_held concurrent_calls hashed_held hashed_calls; do
    want sgcl && { run "$BIN/bench_value_ops" sgcl $op 4096 200; echo "value_ops|$op|4096|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
want go && { run "$T/value_ops" concurrent 4096 200; echo "value_ops|concurrent|4096|go|$(field ns/op)|rss=${RSS}MB"; }
for op in sorted_checked records_checked own_tmap own_hmap own_tmap_checked own_hmap_checked bytes_two bytes_checked span_two span_checked list_each list_checked vector_each vector_checked take_own take_own_checked; do
    for n in 16 1000; do
        want sgcl && { run "$BIN/bench_value_ops" sgcl $op $n; echo "value_ops|$op|$n|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    done
done
fi

if case_ cbor; then
KEY=ns/op
echo "# the encoding module's CBOR and MessagePack: cbor|op|corpus|variant|ns per operation|MB/s (no reference: Go's standard library has neither and no library is on the machine; the JSON of the same corpus is the json case's parse and write; encodemap, encodemapcode, encodeflat, encoderows, decodeflat, decodemap, decodemixed, decodeseq: a program's value by cbor::encode and decode, the json case's stringifymap, stringifymapcode, stringify, stringifyrows, typed, typedmap, typedmixed and typedseq, DESIGN 1507, 1528)"
for c in "parse twitter" "write twitter" "deterministic twitter" "diag twitter" "parse canada" "mp_parse twitter" "mp_write twitter" "walk twitter" "parse_walk twitter" "encodemap 8" "encodemap 1000" "encodemapcode 8" "encodemapcode 1000" "encodeflat 10000" "encoderows 10000" "decodeflat 10000" "decodemap 10000" "decodemixed 10000" "decodeseq vector" "decodeseq deque" "decodeseq list" "decodeseq ptrvector" "decodeseq ownptr"; do read -r op arg <<< "$c"
    want sgcl && { run "$BIN/bench_cbor" sgcl $op $arg; echo "cbor|$op|$arg|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
fi

if case_ yaml; then
KEY=ns/op
echo "# the encoding module's YAML: yaml|op|corpus|variant|ns per document|MB/s (Go's standard library has no YAML: libyaml, when bench_yaml was built with it; the corpora of nativejson-benchmark written as YAML)"
for c in "parse twitter" "parse citm_catalog" "parse deep" "read twitter" "write twitter"; do read -r op arg <<< "$c"
    want sgcl && { run "$BIN/bench_yaml" sgcl $op $arg; echo "yaml|$op|$arg|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    [ "$op" != read ] && want sgcl && { run "$BIN/bench_yaml" libyaml $op $arg; echo "yaml|$op|$arg|libyaml|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
fi

if case_ toml; then
KEY=ns/op
echo "# the encoding module's TOML: toml|op|corpus|variant|ns per document|MB/s (Go's standard library has no TOML and no C or C++ library is on the machine: Python's tomllib, benchmarks/python/toml.py, and json, the JSON of the same data; the corpora of nativejson-benchmark written as TOML, nulls left out)"
for c in "parse twitter" "parse citm_catalog" "parse canada" "parse deep" "read twitter" "write twitter"; do read -r op arg <<< "$c"
    want sgcl && { run "$BIN/bench_toml" sgcl $op $arg; echo "toml|$op|$arg|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    [ "$op" = parse ] && want sgcl && { run "$BIN/bench_toml" json $op $arg; echo "toml|$op|$arg|json|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    [ "$op" = parse ] && want python && {
        capped "$BIN/bench_toml" sgcl parse $arg 0 dump > "$T/$arg.toml"
        run python3 benchmarks/python/toml.py "$T/$arg.toml"; echo "toml|$op|$arg|tomllib|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
fi

if case_ config; then
KEY=ns/op
echo "# the encoding module's ini and dotenv: config|op|variant|ns per document|MB/s (Go's standard library has neither and no C or C++ library is on the machine: INI against Python's configparser, benchmarks/python/ini.py; dotenv has no reference)"
for op in ini_parse ini_read ini_write dotenv_parse dotenv_read dotenv_write; do
    want sgcl && { run "$BIN/bench_config" sgcl $op; echo "config|$op|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
want python && {
    capped "$BIN/bench_config" sgcl ini_parse 0 dump > "$T/bench.ini"
    run python3 benchmarks/python/ini.py "$T/bench.ini"; echo "config|ini_parse|configparser|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
fi

if case_ calendar; then
KEY=ns/op
echo "# the encoding module's iCalendar and vCard: calendar|op|variant|ns per operation|MB/s (no reference: Go's and Python's standard libraries have neither and no library is on the machine)"
for op in ical_parse ical_write expand rrule vcard_parse; do
    want sgcl && { run "$BIN/bench_calendar" sgcl $op; echo "calendar|$op|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
fi

if case_ json_schema; then
KEY=ns/op
echo "# the encoding module's JSON Schema: json_schema|op|variant|ns per operation|MB/s (no reference: Go's and Python's standard libraries have no validator and none is on the machine; nativejson-benchmark's twitter.json against a schema of it)"
for op in compile valid validate annotated; do
    want sgcl && { run "$BIN/bench_json_schema" sgcl $op; echo "json_schema|$op|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
fi

if case_ time; then
KEY=ns/op
echo "# the time module, one call over 4096 instants: time|case|variant|ns per call (std: libc++ std::format, system_clock; Go: package time, http.ParseTime; the cron cases against go/time/cron.go, the usual schedulers' search written out, Go having no cron)"
for c in now fields_utc fields_local offset_now offset_random local_to_instant format_rfc3339 format_http format_pattern format_string parse_rfc3339 parse_http parse_pattern duration_string duration_parse load_cached load_first load_builtin cron_parse cron_next_utc cron_next_local; do
    want sgcl && { run "$BIN/bench_time" $c sgcl; echo "time|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    case $c in now|fields_utc|format_rfc3339|format_http|format_pattern) want std && { run "$BIN/bench_time" $c std; echo "time|$c|std|$(field ns/op)|rss=${RSS}MB"; };; esac
    want go && { run "$T/time" $c; echo "time|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
for c in period_parse period_format period_between period_plus period_zoned; do   # Go has no period: java.time's
    want sgcl && { run "$BIN/bench_time" $c sgcl; echo "time|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx256m Periods $c; echo "time|$c|java-zgc|$(field ns/op)|rss=${RSS}MB"; }
done
want sgcl && { run1 "$BIN/bench_time" load_cold sgcl; echo "time|load_cold|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want go && { run1 "$T/time" load_cold; echo "time|load_cold|go|$(field ns/op)|rss=${RSS}MB"; }
fi

if case_ txt; then
KEY=ns/op
echo "# txt beside Go: txt|case|variant|ns per op (regex_set: 16 patterns of a log over 64 lines, Go 16 MatchString; replace_func: every [a-z]+ of 4000 bytes wrapped by a function, Go ReplaceAllStringFunc; build: (\\d{4})-(\\d{2})-(\\d{2}) compiled, Go regexp.Compile; build_large: a{1000} nineteen times compiled, 19 003 instructions, Go regexp.Compile; letgo: (?:a{1000}){19} compiled and let go of 1000 times, its peak RSS the figure, Go the flat form; replace_html, replace_vars: strings.NewReplacer over 4000 bytes; count_words: 32 words counted, Go a regexp of their alternation; stencil_tree: a template calling itself over a tree of 127 nodes, 7 levels, Go text/template; stencil_calls: a define called for each of 200 rows, Go text/template)"
for c in set replace_func build build_large letgo; do
    want sgcl && { run "$BIN/bench_regex" sgcl $c; echo "txt|regex_$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/regex" $c; echo "txt|regex_$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
for c in replace_html replace_vars count_words; do
    want sgcl && { run "$BIN/bench_multi_search" $c; echo "txt|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/multi_search" $c; echo "txt|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# the stencil over a value of the program: txt|stencil_<case>|variant|ns per page (typed: a described type of four plain fields through its view; typed_ints: ten numbers in a vector; typed_rows: ten described records in a vector, the rows page; typed_map: the same ten in a sorted map; typed_map_nested, typed_map_nested1k: ten and a thousand records of a name and four numbers in a sorted map, each entry's node held (package 1559); typed_getter: typed_rows with the vector read by a getter returning a reference to it, Go a method; typed_recgetter: typed's record read by a getter returning a reference to it, Go a method; DESIGN 1522; Go: text/template over structs of the same fields)"
for c in tree calls typed typed_ints typed_rows typed_map typed_map_nested typed_map_nested1k typed_getter typed_recgetter; do
    want sgcl && { run "$BIN/bench_stencil" sgcl $c; echo "txt|stencil_$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/stencil" $c; echo "txt|stencil_$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
echo "# txt::transliterator::from_rules, a compile of rules read both ways: txt|transliterate_<case>|sgcl|ns per compile (small: 51 bytes; mixed: 2 000 units of variables, contexts, a segment, a property, a call; set_strings: one set of 16 000 strings; set_nested: one set of 16 000 sets; set_uses: a variable's set of 4 096 code points in 3 000 rules and 1 000 filters), no Go side, Go has no transform rules"
for c in small mixed set_strings set_nested set_uses; do
    want sgcl && { run "$BIN/bench_transliterate" $c; echo "txt|transliterate_$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ delay; then
KEY=ns
echo "# async::delay_queue on the manual clock: delay|case|variant|ns per element (insert_receive: 1 M at times in a second, taken as they come due; reset_heavy: 100 k keys reset 10 times each, per operation; insert_earlier: 100 k inserts each earlier than the last, every one re-arming the timer; close: 100 k elements an hour ahead dropped by the close, the close alone; Go: a container/heap with a time.Timer reset when the earliest time moves earlier, written by hand as Go programs do)"
for c in delay_insert_receive delay_reset_heavy delay_insert_earlier delay_close; do
    want sgcl && { run "$BIN/bench_delay" $c; echo "delay|$c|sgcl|$(field ns)|rss=${RSS}MB"; }
    want go && { run "$T/delay" $c; echo "delay|$c|go|$(field ns)|rss=${RSS}MB"; }
done
fi

if case_ slog; then
KEY=ns
echo "# the slog module, a record: slog|case|variant|ns per record (text_info3: three attributes to io::discard; text_rotating: the same to a rotating_file of 16 MB, 3 kept, rotations within the run; syslog_unix: through slog::syslog to a datagram socket a thread drains; Go: log/slog, a rotating writer of lumberjack's shape written out, log/syslog.Dial(\"unixgram\"))"
SD=$(mktemp -d)
for c in text_info3 text_rotating syslog_unix; do
    arg=""; case $c in text_rotating) arg=$SD/app.log;; syslog_unix) arg=$SD/s;; esac
    want sgcl && { run "$BIN/bench_slog" $c $arg; echo "slog|$c|sgcl|$(field ns)|rss=${RSS}MB"; rm -f $SD/*(N); }
    want go && { run "$T/slog" $c $arg; echo "slog|$c|go|$(field ns)|rss=${RSS}MB"; rm -f $SD/*(N); }
done
rmdir $SD
echo "# slog's phase-1b cases: slog|case|variant|ns per record (fanout_text_json: slog::fanout of a text and a JSON logger to io::discard, Go: slog.NewMultiHandler; context_text: text_info3 in a task with two attributes of slog::with_context, Go: a handler adding the attributes of the record's context.Context; color_text: text_info3 in colour, no Go side)"
echo "# slog's redaction inside a container value: slog|case|variant|ns per record (text_map16: a described request whose headers field is a sorted_map of 16 entries, one of them authorization, under the default list, each key looked at (DESIGN 1005); _noredact: options::redact = {}; json_: the same as JSON; handler_map16: the record to a handler of the program that does nothing, as it is, the list in it for a read of a value (Go: the handler of handler_info5_redact); handler_read_map16(_noredact): to a handler that reads every value's text, a group's attributes one by one, the map's keys looked at as it reads (Go: the same handler behind handler_info5_redact's ReplaceAttr, or alone); text_doc16(_noredact): a json document of the same 16 members as an attribute's value, its text made when written, its member names looked at (Go: json.Marshal of a map[string]any per record, as a string); text_hmap16, json_hmap16: text_map16 with the headers in a hashed map, written in its keys' order (DESIGN 1550); Go: slog.Group of the path and the headers map, a ReplaceAttr redacting the same keys, which does not reach a map's keys)"
for c in text_map16 text_map16_noredact json_map16 json_map16_noredact handler_map16 handler_read_map16 handler_read_map16_noredact text_doc16 text_doc16_noredact text_hmap16 json_hmap16; do
    want sgcl && { run "$BIN/bench_slog" $c; echo "slog|$c|sgcl|$(field ns)|rss=${RSS}MB"; }
    want go && { run "$T/slog" $c; echo "slog|$c|go|$(field ns)|rss=${RSS}MB"; }
done
echo "# slog over a described type with a container member: slog|case|variant|ns per record (text_order10: an order of ten described items in a vector, options::redact = {}; json_: the same as JSON; itemmap10: the items in a sorted_map under their names; ordergetter: order10 with the items read by a getter returning a reference to the vector, Go a method's slice; itemgetter: a described line whose item is read by a getter returning a reference to the record, Go a method's struct; handler_order_hook: text_order10's record to a handler of the program that does nothing, the default redaction and a replace_attr that allows every attribute, the record scanned where it lies, no copy (Go: the handler of handler_info5_hook, its hook into groups); handler_group_hook, handler_group_redact: text_info5's record with status and user in a group, to that handler with and without the hook; handler_status_hook, handler_statuskeep_hook: a described status of an int, an enum and a string to that handler with the hook, the enum omit_empty or not, scanned where it lies either way (an enum's emptiness its underlying value: DESIGN 1650, #64); DESIGN 1522; Go: slog.Group of the id and a []item or map[string]item, of the three fields for the status cases)"
for c in text_order10 json_order10 text_itemmap10 json_itemmap10 text_ordergetter json_ordergetter text_itemgetter json_itemgetter handler_order_hook handler_group_hook handler_group_redact handler_status_hook handler_statuskeep_hook; do
    want sgcl && { run "$BIN/bench_slog" $c; echo "slog|$c|sgcl|$(field ns)|rss=${RSS}MB"; }
    want go && { run "$T/slog" $c; echo "slog|$c|go|$(field ns)|rss=${RSS}MB"; }
done
echo "# slog over a container whose elements run the program's code: slog|case|variant|ns per record (heldlist16, heldlist1000: info with a described holder whose field is a list of that many values of a type with its own to_text, written from held nodes; heldsorted: the same values in a sorted_map under string keys; heldhashed: in a hashed map; json_: the same as JSON; Go: a struct with String() and MarshalJSON() in a slice or a map)"
for c in text_heldlist16 text_heldlist1000 text_heldsorted16 text_heldsorted1000 text_heldhashed16 text_heldhashed1000 json_heldlist16 json_heldlist1000 json_heldsorted16 json_heldsorted1000 json_heldhashed16 json_heldhashed1000; do
    want sgcl && { run "$BIN/bench_slog" $c; echo "slog|$c|sgcl|$(field ns)|rss=${RSS}MB"; }
    want go && { run "$T/slog" $c; echo "slog|$c|go|$(field ns)|rss=${RSS}MB"; }
done
for c in fanout_text_json context_text color_text; do
    want sgcl && { run "$BIN/bench_slog" $c; echo "slog|$c|sgcl|$(field ns)|rss=${RSS}MB"; }
    [ $c = color_text ] && continue
    want go && { run "$T/slog" $c; echo "slog|$c|go|$(field ns)|rss=${RSS}MB"; }
done
fi

if case_ ssh; then
KEY=ns/op
echo "# the net module's SSH: ssh|case|variant|ns per operation|MB/s (Go: golang.org/x/crypto/ssh from the module cache, both sides in one process on the loopback; handshake: a TCP connection, curve25519-sha256, Ed25519 host and user keys, the authentication, per connection; handshake_mlkem: the module's default mlkem768x25519-sha256, no Go side; exec: a session running true on a kept connection, per session; throughput_gcm, throughput_chacha: 1 GB into a session's input in writes of 32 KB, aes128-gcm@openssh.com or chacha20-poly1305@openssh.com, per write; throughput_down_gcm, throughput_down_chacha: the same the other way, the server writing to the session's output; to_openssh_*, parse_openssh_*: a key file's text written and read, no passphrase, per file)"
# the Go side: a module of its own (golang.org/x/crypto), its go.mod written when missing
# (go.mod and go.sum are not kept in the tree), built from the module cache without the network
[ -f benchmarks/go/ssh/go.mod ] || printf 'module sshbench\n\ngo 1.26\n\nrequire golang.org/x/crypto v0.31.0\n' > benchmarks/go/ssh/go.mod
(cd benchmarks/go/ssh && GOFLAGS=-mod=mod GOPROXY=off GOSUMDB=off go build -o "$T/ssh" .) || echo "# ssh: golang.org/x/crypto v0.31.0 is not in the module cache: no Go side"
for c in handshake handshake_mlkem exec throughput_gcm throughput_chacha throughput_down_gcm throughput_down_chacha throughput_small to_openssh_ed25519 to_openssh_p256 to_openssh_rsa parse_openssh_ed25519 parse_openssh_p256 parse_openssh_rsa; do
    want sgcl && { run "$BIN/bench_ssh" $c sgcl; echo "ssh|$c|sgcl|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
    [ $c != handshake_mlkem ] && [ -x "$T/ssh" ] && want go && { run "$T/ssh" $c; echo "ssh|$c|go|$(field ns/op)|$(field MB/s)|rss=${RSS}MB"; }
done
# known_hosts::check from a literal and from a kept string: no Go side (x/crypto's knownhosts is no standard library)
for c in known_hosts_literal known_hosts_kept; do
    want sgcl && { run "$BIN/bench_ssh" $c sgcl; echo "ssh|$c|sgcl|$(field ns/op)|-|rss=${RSS}MB"; }
done
fi

if case_ sftp; then
KEY=MB/s
echo "# the net module's SFTP: sftp|case|client-server|MB/s|ns per file (a file of 512 MB through SFTP, the connection included; client sgcl: net::sftp::client upload or download, openssh: /usr/bin/sftp -b; server sgcl: net::sftp::serve in the benchmark's process, openssh: /usr/sbin/sshd run unprivileged on a loopback port with /usr/libexec/sftp-server; curve25519-sha256, aes128-gcm@openssh.com, Ed25519 keys; no Go side: no SFTP package in the module cache)"
if [ -x /usr/sbin/sshd ] && [ -x /usr/bin/sftp ] && [ -x /usr/libexec/sftp-server ]; then
for c in upload download; do for pair in "sgcl sgcl" "sgcl openssh" "openssh sgcl" "openssh openssh"; do
    p=(${=pair})
    want sgcl && { run "$BIN/bench_ssh" sftp_$c sgcl $p[1] $p[2]; echo "sftp|$c|$p[1]-$p[2]|$(field MB/s)|$(field ns/op)|rss=${RSS}MB"; }
done; done
else
echo "# sftp: OpenSSH (sshd, sftp, sftp-server) not installed"
fi
fi

if case_ jose; then
KEY=ns/op
echo "# crypto::jose: jose|case|variant|ns per operation (jwt_*_sign: a JWT of five claims signed; jwt_*_verify: that token verified, its claims read and checked; jwt_hs256_verify_cstr: the same token given as a C string; jwe_dir_a256gcm, jwe_ecdh_es_a128cbc: 1 KB encrypted and decrypted again; jwk_parse_ec: a public JWK of P-256 read into a key; jwk_parse_rsa_verify: a public JWK of RSA 2048 read and an RS256 JWT verified with it; Go: JOSE written by hand over the standard library, which has none)"
for c in jwt_hs256_sign jwt_hs256_verify jwt_hs256_verify_cstr jwt_es256_sign jwt_es256_verify jwt_es512_sign jwt_es512_verify jwt_rs256_sign jwt_rs256_verify jwt_eddsa_sign jwt_eddsa_verify jwe_dir_a256gcm jwe_ecdh_es_a128cbc jwk_parse_ec jwk_parse_rsa_verify; do
    want sgcl && { run "$BIN/bench_jose" $c sgcl; echo "jose|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/jose" $c; echo "jose|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ hpke; then
KEY=ns/op
echo "# crypto::hpke: hpke|case|variant|ns per operation (seal_*, open_*: a single-shot seal of 1 KB and its open, DHKEM of the curve with HKDF of its hash and AES-128-GCM, P-384 with AES-256-GCM; context_seal: 1 KB under a context made once; export: 32 bytes exported from it; Go: crypto/hpke)"
for c in seal_x25519 open_x25519 seal_p256 open_p256 seal_p384 open_p384 seal_p521 open_p521 context_seal export; do
    want sgcl && { run "$BIN/bench_hpke" $c sgcl; echo "hpke|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/hpke" $c; echo "hpke|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ mldsa; then
KEY=ns/op
echo "# crypto::mldsa: mldsa|case|variant|ns per operation (keygen_*: a key of a fixed seed and its public key's bytes; sign_*: a hedged signature of 64 bytes, no context; verify_*: its verification under a public key made once; Go: crypto/mldsa)"
for c in keygen_44 sign_44 verify_44 keygen_65 sign_65 verify_65 keygen_87 sign_87 verify_87; do
    want sgcl && { run "$BIN/bench_mldsa" $c sgcl; echo "mldsa|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/mldsa" $c; echo "mldsa|$c|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ slhdsa; then
KEY=ns/op
echo "# crypto::slhdsa: slhdsa|case|variant|ns per operation (keygen_*: a key of fixed seeds; sign_*: a hedged signature of 64 bytes, no context; verify_*: its verification; no Go side: Go has no SLH-DSA, the reference is OpenSSL 3.6 measured outside the tree)"
for c in keygen_sha2_128s sign_sha2_128s verify_sha2_128s sign_sha2_128f verify_sha2_128f sign_sha2_192f sign_sha2_256f sign_shake_128s sign_shake_128f verify_shake_128f; do
    want sgcl && { run "$BIN/bench_slhdsa" $c sgcl; echo "slhdsa|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ pkcs12; then
KEY=ns/op
echo "# crypto::pkcs12: pkcs12|case|variant|ns per operation (encode_*: a file of a key and its certificate as OpenSSL 3 writes one, PBES2 with PBKDF2-HMAC-SHA-256 of 2048 iterations and AES-256-CBC, an HMAC-SHA-256 MAC; parse_*: that file read; no Go side: Go has no PKCS #12, the reference is OpenSSL 3.6's PKCS12_create and PKCS12_parse measured outside the tree)"
for c in encode_p256 parse_p256 encode_rsa parse_rsa; do
    want sgcl && { run "$BIN/bench_pkcs12" $c sgcl; echo "pkcs12|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ cms; then
KEY=ns/op
echo "# crypto::cms: cms|case|variant|ns per operation over 1 KB (sign_*: a SignedData with signed attributes and the certificate; verify_*: its digest, signature and chain; encrypt_*: an AuthEnvelopedData of AES-256-GCM, ECDH-ES with the X9.63 KDF and AES key wrap or RSAES-OAEP-SHA-256; decrypt_*: its decryption; no Go side: Go has no CMS, the reference is OpenSSL 3.6's CMS_sign/verify/encrypt/decrypt measured outside the tree)"
for c in sign_p256 verify_p256 encrypt_p256 decrypt_p256 sign_rsa verify_rsa encrypt_rsa decrypt_rsa; do
    want sgcl && { run "$BIN/bench_cms" $c sgcl; echo "cms|$c|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ hash; then
KEY=ns/op
echo "# the hash module, one call over random bytes: hash|case|length|variant|ns per call|GB/s (Go: hash/crc32, crc64, adler32, fnv, maphash; github.com/zeebo/xxh3, github.com/dchest/siphash; an FNV Reset, Write and Sum)"
for c in crc32 crc32c crc64 crc64_iso adler32 fnv32a fnv64a fnv128a xxh3_64 xxh3_128 xxh3_64-seeded maphash siphash; do for len in 16 64 1024 65536 1048576; do
    want sgcl && { run "$BIN/bench_hash" $c sgcl $len; echo "hash|$c|$len|sgcl|$(field ns/op)|$(field GB/s)|rss=${RSS}MB"; }
    want go && { run "$T/hash" $c $len; echo "hash|$c|$len|go|$(field ns/op)|$(field GB/s)|rss=${RSS}MB"; }
done; done
for len in 16 64 1024 65536; do want sgcl && { run "$BIN/bench_hash" string-hash sgcl $len; echo "hash|string-hash|$len|sgcl|$(field ns/op)|$(field GB/s)|rss=${RSS}MB"; }; done
# DESIGN 1015: ring and rendezvous, a structure of n nodes made node by node, a pick, an add and remove; no Go side
for c in ring-build ring-pick ring-churn rendezvous-build rendezvous-pick rendezvous-churn; do for len in 100 10000; do
    want sgcl && { run "$BIN/bench_hash" $c sgcl $len; echo "hash|$c|$len|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done; done
# phase 1b: hash::crc of two reflected models against Go's MakeTable of the same polynomials, hash::jump against
# the paper's code in Go; MurmurHash3 and the table paths of crc (MODBUS, MPEG-2, a model of one's own) have no Go side
for c in crc-autosar crc-nvme; do for len in 16 64 1024 65536 1048576; do
    want sgcl && { run "$BIN/bench_hash" $c sgcl $len; echo "hash|$c|$len|sgcl|$(field ns/op)|$(field GB/s)|rss=${RSS}MB"; }
    want go && { run "$T/hash" $c $len; echo "hash|$c|$len|go|$(field ns/op)|$(field GB/s)|rss=${RSS}MB"; }
done; done
# crc32's copy_from over a stream (32 KB a read) against Go's io.Copy into crc32.NewIEEE() (DESIGN 836)
for len in 65536 1048576; do
    want sgcl && { run "$BIN/bench_hash" crc32-copy sgcl $len; echo "hash|crc32-copy|$len|sgcl|$(field ns/op)|$(field GB/s)|rss=${RSS}MB"; }
    want go && { run "$T/hash" crc32-copy $len; echo "hash|crc32-copy|$len|go|$(field ns/op)|$(field GB/s)|rss=${RSS}MB"; }
done
want sgcl && { run "$BIN/bench_hash" jump sgcl 16; echo "hash|jump|1000 buckets|sgcl|$(field ns/op)|rss=${RSS}MB"; }
want go && { run "$T/hash" jump 16; echo "hash|jump|1000 buckets|go|$(field ns/op)|rss=${RSS}MB"; }
for c in murmur3_32 murmur3_128 crc-modbus crc-mpeg2 crc-own; do for len in 16 64 1024 65536; do
    want sgcl && { run "$BIN/bench_hash" $c sgcl $len; echo "hash|$c|$len|sgcl|$(field ns/op)|$(field GB/s)|rss=${RSS}MB"; }
done; done
# XXH32 and XXH64: Go's standard library has neither; the other side is libxxhash (bench_hash's xxhash variant)
XXHASH=$(probe "$BIN/bench_hash" xxh32 xxhash 16 && echo yes || true)
for c in xxh32 xxh64; do for len in 16 64 1024 65536 1048576; do
    want sgcl && { run "$BIN/bench_hash" $c sgcl $len; echo "hash|$c|$len|sgcl|$(field ns/op)|$(field GB/s)|rss=${RSS}MB"; }
    [ -n "$XXHASH" ] && { run "$BIN/bench_hash" $c xxhash $len; echo "hash|$c|$len|xxhash|$(field ns/op)|$(field GB/s)|rss=${RSS}MB"; }
done; done
fi

if case_ crypto; then
KEY=ns/op
echo "# the crypto module's additions of phase 1 against OpenSSL (bench_crypto's openssl side; blake3: the authors' C library, its reference side) and, where Go's standard library has them, Go (benchmarks/go/crypto): crypto|case|length|variant|ns per call (md5: a one-shot digest, Go's crypto/md5; cshake: Go's crypto/sha3; kmac, aes128cmac, CCM, GCM-SIV, XTS: OpenSSL, Go has none (XTS: x/crypto/xts, measured outside the tree); turboshake128, kt128, kt256: no reference on this machine; BLAKE2, Argon2, scrypt and bcrypt are in golang.org/x/crypto only: their Go side is measured outside the tree; argon2id: KiB of memory, scrypt: N, bcrypt: the cost; p521-*: bench_ecc, per operation, Go's crypto/ecdsa and crypto/ecdh; random: random::fill of length bytes into a buffer made once, OpenSSL's RAND_bytes, Go's crypto/rand.Read)"
for c in blake2b_512 blake2s_256 blake2b_mac blake2s_mac; do for len in 64 1024 65536; do
    for v in sgcl openssl; do want sgcl && { run "$BIN/bench_crypto" $c $v $len; echo "crypto|$c|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
done; done
for c in blake3 blake3-xof; do for len in 64 1024 65536 1048576; do
    for v in sgcl reference; do want sgcl && { run "$BIN/bench_crypto" $c $v $len; echo "crypto|$c|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
done; done
for spec in argon2id:65536 scrypt:16384 bcrypt:10 aes256kw:32 totp:0; do c=${spec%%:*}; len=${spec#*:}
    for v in sgcl openssl; do [ $c = bcrypt ] && [ $v = openssl ] && continue; want sgcl && { run "$BIN/bench_crypto" $c $v $len; echo "crypto|$c|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    [ $c = totp ] && want go && { run "$T/crypto" totp; echo "crypto|totp|0|go|$(field ns/op)|rss=${RSS}MB"; }
done
for c in key-pem-read key-pem-write; do   # the base64 of a secret in constant time (DESIGN 1484): sgcl and Go
    want sgcl && { run "$BIN/bench_crypto" $c sgcl 0; echo "crypto|$c|0|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/crypto" $c; echo "crypto|$c|0|go|$(field ns/op)|rss=${RSS}MB"; }
done
for len in 64 1024 65536; do
    for v in sgcl openssl; do want sgcl && { run "$BIN/bench_crypto" md5 $v $len; echo "crypto|md5|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want go && { run "$T/crypto" md5 $len; echo "crypto|md5|$len|go|$(field ns/op)|rss=${RSS}MB"; }
done
for c in cshake128 cshake256 shake128 shake128-of; do for len in 64 1024 65536; do
    for v in sgcl openssl; do [ $v = openssl ] && [ $c != shake128 ] && continue; want sgcl && { run "$BIN/bench_crypto" $c $v $len; echo "crypto|$c|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want go && { run "$T/crypto" $c $len; echo "crypto|$c|$len|go|$(field ns/op)|rss=${RSS}MB"; }
done; done
for c in kmac128 kmac256 aes128cmac; do for len in 64 1024 65536; do
    for v in sgcl openssl; do want sgcl && { run "$BIN/bench_crypto" $c $v $len; echo "crypto|$c|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
done; done
# TurboSHAKE and KangarooTwelve: no reference on this machine (Go, OpenSSL and Python have neither); beside SHAKE128
for c in turboshake128 kt128 kt256; do for len in 64 8192 65536 1048576; do
    want sgcl && { run "$BIN/bench_crypto" $c sgcl $len; echo "crypto|$c|$len|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done; done
for c in aes128ccm-seal aes128ccm-open aes128gcmsiv-seal aes256gcmsiv-seal; do for len in 64 1024 16384; do
    for v in sgcl openssl; do want sgcl && { run "$BIN/bench_crypto" $c $v $len; echo "crypto|$c|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
done; done
for c in aes128xts-encrypt aes128xts-decrypt aes256xts-encrypt; do for len in 512 4096 65536; do
    for v in sgcl openssl; do want sgcl && { run "$BIN/bench_crypto" $c $v $len; echo "crypto|$c|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
done; done
# age, XML Signature: no reference on this machine (no age or xmlsec library; Go's standard library has no
# ChaCha20-Poly1305, so a Go age by hand needs golang.org/x/crypto and is not committed)
for spec in age-encrypt:1048576 age-decrypt:1048576 xmldsig-sign:4096 xmldsig-verify:4096; do c=${spec%%:*}; len=${spec#*:}
    want sgcl && { run "$BIN/bench_crypto" $c sgcl $len; echo "crypto|$c|$len|sgcl|$(field ns/op)|rss=${RSS}MB"; }
done
# COSE_Sign1 and a WebAuthn login, ES256: Go has neither; its side is written by hand on crypto/ecdsa and encoding/json
for spec in cose-verify:256 webauthn-login:0; do c=${spec%%:*}; len=${spec#*:}
    want sgcl && { run "$BIN/bench_crypto" $c sgcl $len; echo "crypto|$c|$len|sgcl|$(field ns/op)|rss=${RSS}MB"; }
    want go && { run "$T/crypto" $c $len; echo "crypto|$c|$len|go|$(field ns/op)|rss=${RSS}MB"; }
done
for c in aes256cbc-encrypt aes256cbc-decrypt; do for len in 64 1024 65536; do
    for v in sgcl openssl; do want sgcl && { run "$BIN/bench_crypto" $c $v $len; echo "crypto|$c|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want go && { run "$T/crypto" $c $len; echo "crypto|$c|$len|go|$(field ns/op)|rss=${RSS}MB"; }
done; done
# ChaCha20-Poly1305 and its two halves at the lengths protocols use (a
# datagram 1350, a TLS record 16384), against OpenSSL; XChaCha20-Poly1305
# sgcl only (OpenSSL has none); Go's side is golang.org/x/crypto, measured
# outside the tree
for c in chachapoly-seal chachapoly-open xchachapoly-seal xchachapoly-open chacha20 poly1305; do for len in 64 256 1024 1350 16384 65536 1048576; do
    for v in sgcl openssl; do [ $v = openssl ] && [ "${c#x}" != "$c" ] && continue; want sgcl && { run "$BIN/bench_crypto" $c $v $len; echo "crypto|$c|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
done; done
for len in 32 1025 4096 65536; do
    for v in sgcl openssl; do want sgcl && { run "$BIN/bench_crypto" random $v $len; echo "crypto|random|$len|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want go && { run "$T/crypto" random $len; echo "crypto|random|$len|go|$(field ns/op)|rss=${RSS}MB"; }
done
for c in p521-keygen p521-sign p521-verify p521-ecdh; do
    for v in sgcl openssl; do want sgcl && { run "$BIN/bench_ecc" $c $v; echo "crypto|$c|0|$v|$(field ns/op)|rss=${RSS}MB"; }; done
    want go && { run "$T/crypto" $c; echo "crypto|$c|0|go|$(field ns/op)|rss=${RSS}MB"; }
done
fi

if case_ compress; then
KEY=MB/s
echo "# the compress module over 8 MB of text: compress|case|variant|MB/s of the uncompressed side|compressed/original (zlib: the system's libz; Go: compress/flate, compress/gzip)"
for c in deflate-1 deflate-6 deflate-7 deflate-8 deflate-9 deflate-text deflate-short inflate gunzip-stream; do
    for v in sgcl zlib; do want sgcl && { run "$BIN/bench_compress" $c $v; echo "compress|$c|$v|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }; done
    want go && { run "$T/compress" $c; echo "compress|$c|go|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
done
# the streams as handles (DESIGN 872): a writer or a reader made per call over an io::buffer, written in one
# write and closed, or read 64 KB at a time to its end; small is 256 B of the text (the cost of making a
# stream), large 1 MB; Go: compress/flate, zlib, gzip and lzw (no brotli, lz4, snappy, zstd, lzma, xz or
# bzip2 writer in its standard library)
for s in small large; do
    for f in flate zlib gzip lzw brotli lz4 snappy zstd bzip2 lzma xz; do
        for d in encode decode; do
            c=stream-$d-$f-$s
            want sgcl && { run "$BIN/bench_compress" $c sgcl; echo "compress|$c|sgcl|$(field MB/s)|$(field ratio)|ns/op=$(field ns/op)|rss=${RSS}MB"; }
            case $f in flate|zlib|gzip|lzw) want go && { run "$T/compress" $c; echo "compress|$c|go|$(field MB/s)|$(field ratio)|ns/op=$(field ns/op)|rss=${RSS}MB"; };; esac
        done
    done
done
# holders let go of mid-work and their closed controls (DESIGN 1417): n streams or archive readers and writers
# dropped without close() or closed, no collection forced, one loop a process: the peak resident memory, the
# collector's cycles and CPU time; no reference (a loop of the collector's, no Go side)
for c in stream-letgo-encode-lzma-400 stream-closed-encode-lzma-100 stream-letgo-encode-lz4-400 stream-letgo-flush-brotli-100 \
         stream-letgo-decode-bzip2-400 stream-closed-decode-bzip2-400 stream-letgo-decode-lz4-400 archive-letgo-7z-write-80 \
         archive-closed-zip-write-100 archive-letgo-tar-read-400; do
    KEY=ms
    want sgcl && { run "$BIN/bench_compress" $c sgcl; echo "compress|$c|sgcl|$(field ms) ms|cycles=$(field cycles)|gc_cpu=$(field gc_cpu_s)s|rss=${RSS}MB"; }
done
KEY=MB/s
# LZ4: Go's standard library has none; the other side is liblz4 (bench_lz4's liblz4 variant, where the build found it)
LZ4LIB=$(probe "$BIN/bench_lz4" decode-raw liblz4 && echo yes || true)
for c in decode-text decode-binary decode-raw stream-decode encode-f8 encode-1 encode-3 encode-9 encode-12; do
    want sgcl && { run "$BIN/bench_lz4" $c sgcl; echo "compress|lz4-$c|sgcl|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
    [ -n "$LZ4LIB" ] && { run "$BIN/bench_lz4" $c liblz4; echo "compress|lz4-$c|liblz4|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
done
# Snappy: no reference library (Go's standard library has none, nor does Homebrew here); LZ4's fast level beside it for orientation
for c in encode-block decode-block encode-framed decode-framed decode-binary; do
    want sgcl && { run "$BIN/bench_snappy" $c sgcl; echo "compress|snappy-$c|sgcl|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
    run "$BIN/bench_snappy" $c lz4; echo "compress|snappy-$c|lz4|$(field MB/s)|$(field ratio)|rss=${RSS}MB"
done
# zstd: Go's standard library has none; the other side is libzstd (bench_zstd's libzstd variant, where the build found it)
ZSTDLIB=$(probe "$BIN/bench_zstd" encode-f50 libzstd && echo yes || true)
for c in decode-1 decode-3 decode-9 decode-19 decode-binary decode-small decode-small-sized stream-decode encode-f5 encode-1 encode-3 encode-6 encode-9 encode-12 encode-16 encode-19; do
    want sgcl && { run "$BIN/bench_zstd" $c sgcl; echo "compress|zstd-$c|sgcl|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
    [ -n "$ZSTDLIB" ] && { run "$BIN/bench_zstd" $c libzstd; echo "compress|zstd-$c|libzstd|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
done
# zstd dictionary training (phase 1b): 2000 JSON records into 110 KB, against libzstd's ZDICT_trainFromBuffer; ms per training, the ratio of the records compressed with the dictionary
if [ -n "$ZSTDLIB" ]; then KEY=ms/op
    want sgcl && { run "$BIN/bench_zstd" train sgcl; echo "compress|zstd-train|sgcl|$(field ms/op) ms|$(field ratio)|rss=${RSS}MB"; }
    run "$BIN/bench_zstd" train libzstd; echo "compress|zstd-train|libzstd|$(field ms/op) ms|$(field ratio)|rss=${RSS}MB"
KEY=MB/s; fi
# bzip2: the compressor and the decoder against the system's libbz2 (Go's standard library has no compressor)
for c in encode-1 encode-9 decode-9; do
    want sgcl && { run "$BIN/bench_bzip2" $c sgcl; echo "compress|bzip2-$c|sgcl|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
    run "$BIN/bench_bzip2" $c libbz2; echo "compress|bzip2-$c|libbz2|$(field MB/s)|$(field ratio)|rss=${RSS}MB"
done
# brotli: Go's standard library has none; the other side is libbrotli (bench_brotli's libbrotli variant, where the build found it)
BROTLILIB=$(probe "$BIN/bench_brotli" encode-0 libbrotli && echo yes || true)
for c in decode-1 decode-5 decode-11 decode-binary stream-decode encode-0 encode-1 encode-2 encode-4 encode-5 encode-7 encode-9 encode-11; do
    want sgcl && { run "$BIN/bench_brotli" $c sgcl; echo "compress|brotli-$c|sgcl|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
    [ -n "$BROTLILIB" ] && { run "$BIN/bench_brotli" $c libbrotli; echo "compress|brotli-$c|libbrotli|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
done
KEY=ms/open
want sgcl && { run "$BIN/bench_compress" zip-open sgcl; echo "compress|zip-open|sgcl|$(field ms/open) ms|rss=${RSS}MB"; }
want go && { run "$T/compress" zip-open; echo "compress|zip-open|go|$(field ms/open) ms|rss=${RSS}MB"; }
# the same archive opened from its file (sgcl: through io::random_source, DESIGN 790; Go: zip.NewReader over the *os.File)
want sgcl && { run "$BIN/bench_compress" zip-open-file sgcl "$T/bench_open.zip"; echo "compress|zip-open-file|sgcl|$(field ms/open) ms|rss=${RSS}MB"; }
want go && { run "$T/compress" zip-open-file "$T/bench_open_go.zip"; echo "compress|zip-open-file|go|$(field ms/open) ms|rss=${RSS}MB"; }
# a file of 64 bytes added to a zip archive in memory, stored, by its path given as C text or as a kept string
# (DESIGN 967; Go: os.Open, Stat, zip.FileInfoHeader, CreateHeader, io.Copy); ns per file
KEY=ns/op
for c in zip-add-file-ctext zip-add-file-kept; do
    want sgcl && { run "$BIN/bench_compress" $c sgcl "$T/bench_add_file.txt"; echo "compress|$c|sgcl|$(field ns/op) ns|rss=${RSS}MB"; }
done
want go && { run "$T/compress" zip-add-file "$T/bench_add_file_go.txt"; echo "compress|zip-add-file|go|$(field ns/op) ns|rss=${RSS}MB"; }
# the archive writers in one shape (DESIGN 1023): 1000 entries of 64 bytes, or one of 64 MiB, into an archive in memory
# (zip stored and 7z copy through add, tar through write_header and write; Go: archive/zip CreateHeader and Write,
# archive/tar WriteHeader and Write; no Go 7z in the standard library); ns per entry, MB/s; a stored AES-256 entry of
# 64 MiB read through archive::reader (no Go side: no AES in archive/zip); zip::archive::from of a 64 MiB archive from a
# vector<byte> (kept) and from a span (copied once)
for f in zip 7z tar; do
    KEY=ns/op
    want sgcl && { run "$BIN/bench_compress" archive-add-small sgcl $f; echo "compress|archive-add-small-$f|sgcl|$(field ns/op) ns|rss=${RSS}MB"; }
    case $f in zip|tar) want go && { run "$T/compress" archive-add-small $f; echo "compress|archive-add-small-$f|go|$(field ns/op) ns|rss=${RSS}MB"; };; esac
    KEY=MB/s
    want sgcl && { run "$BIN/bench_compress" archive-add-large sgcl $f; echo "compress|archive-add-large-$f|sgcl|$(field MB/s)|rss=${RSS}MB"; }
    case $f in zip|tar) want go && { run "$T/compress" archive-add-large $f; echo "compress|archive-add-large-$f|go|$(field MB/s)|rss=${RSS}MB"; };; esac
done
KEY=MB/s
want sgcl && { run "$BIN/bench_compress" zip-read-aes sgcl; echo "compress|zip-read-aes-reader|sgcl|$(field MB/s)|rss=${RSS}MB"; }
KEY=ns/op
for c in zip-from-slice zip-from-span; do
    want sgcl && { run "$BIN/bench_compress" $c sgcl; echo "compress|$c|sgcl|$(field ns/op) ns|rss=${RSS}MB"; }
done
# the text form of snappy::compress on 108 bytes, from a literal and from a kept string (DESIGN 967); no reference
for c in text-literal text-kept; do
    want sgcl && { run "$BIN/bench_snappy" $c sgcl; echo "compress|snappy-$c|sgcl|$(field ns/op) ns|rss=${RSS}MB"; }
done
KEY=ms/open
# tar inside bzip2, zstd and lz4: bench_compress's archive of 1000 entries of 8 KB, wrapped by the commands; read
# entry by entry (Go: archive/tar over compress/bzip2; zstd and lz4: no Go side, the format's reader alone beside it,
# what the tar layer adds; the readers themselves are held against libzstd and liblz4 above)
KEY=MB/s
capped "$BIN/bench_compress" tar-make "$T/bench.tar" && bzip2 -9 -kc "$T/bench.tar" > "$T/bench.tar.bz2" && zstd -q -f "$T/bench.tar" -o "$T/bench.tar.zst" && lz4 -q -f "$T/bench.tar" "$T/bench.tar.lz4"
want sgcl && { run "$BIN/bench_compress" tar-read sgcl "$T/bench.tar.bz2"; echo "compress|tar-read-bz2|sgcl|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
want go && { run "$T/compress" tar-read "$T/bench.tar.bz2"; echo "compress|tar-read-bz2|go|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
for x in zst lz4; do
    for v in sgcl stream; do want sgcl && { run "$BIN/bench_compress" tar-read $v "$T/bench.tar.$x"; echo "compress|tar-read-$x|$v|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }; done
done
# zip of 64 entries of 128 KB of the text in each method, read whole (Go: archive/zip, compress/bzip2 registered for
# method 12; Go has no LZMA, zstd, xz or AES in its standard library); aes: stored under WinZip AES-256, a PBKDF2 of
# 1000 rounds an entry (no Go side; its crypto alone was held against OpenSSL's AES-256-CTR, HMAC-SHA1 and PBKDF2)
for m in store deflate bzip2 lzma zstd xz; do
    capped "$BIN/bench_compress" zip-make "$T/bench_$m.zip" $m
    want sgcl && { run "$BIN/bench_compress" zip-read sgcl "$T/bench_$m.zip"; echo "compress|zip-read-$m|sgcl|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
    case $m in store|deflate|bzip2) want go && { run "$T/compress" zip-read "$T/bench_$m.zip"; echo "compress|zip-read-$m|go|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; };; esac
    # the same archive read from its file (sgcl: through io::random_source, DESIGN 790)
    case $m in store|deflate)
        want sgcl && { run "$BIN/bench_compress" zip-read-file sgcl "$T/bench_$m.zip"; echo "compress|zip-read-file-$m|sgcl|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
        want go && { run "$T/compress" zip-read-file "$T/bench_$m.zip"; echo "compress|zip-read-file-$m|go|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; };;
    esac
done
capped "$BIN/bench_compress" zip-make "$T/bench_aes.zip" store pw
want sgcl && { run "$BIN/bench_compress" zip-read sgcl "$T/bench_aes.zip" pw; echo "compress|zip-read-aes|sgcl|$(field MB/s)|$(field ratio)|rss=${RSS}MB"; }
fi

if case_ bt; then
KEY=wall
echo "# binary-trees: bt|depth|threads|variant|wall s|cpu s|rss MB"
for d in 16 18 21; do for t in 1 4; do
    for v in sgcl unique shared; do want $v && { run "$BIN/bench_binary_trees" $v $d $t; echo "bt|$d|$t|$v|$(field wall)|$(field cpu)|$RSS|rss=${RSS}MB"; }; done
    want go && { run "$T/binary_trees" $d $t; echo "bt|$d|$t|go|$(field wall)|$(field cpu)|$RSS|rss=${RSS}MB"; }
    XMX=256m; [ $d -ge 18 ] && XMX=512m; [ $d -ge 21 ] && XMX=1g
    want java-zgc && { run "${JAVA[@]}" -Xmx$XMX BinaryTrees $d $t; echo "bt|$d|$t|java-zgc|$(field wall)|$(field cpu)|$RSS|rss=${RSS}MB"; }
done; done
fi

if case_ graph; then
KEY=ops/s
echo "# graph, 16 threads, 3 s: graph|roots|variant|insert p50|p99|p99.9|walk p50|p99|p99.9|drop-all ms|ops/s|cpu s|rss MB"
gfields() { local ins=$(echo "$OUT" | grep '^insert'); local wlk=$(echo "$OUT" | grep '^walk'); local p() { echo "$1" | tr ' ' '\n' | grep "^$2=" | cut -d= -f2; }; echo "$(p "$ins" p50)|$(p "$ins" p99)|$(p "$ins" p99.9)|$(p "$wlk" p50)|$(p "$wlk" p99)|$(p "$wlk" p99.9)|$(field max)|$(field ops/s)|$(field cpu)|$RSS|rss=${RSS}MB"; }
for r in 4096 65536; do
    for v in sgcl shared; do want $v && { run "$BIN/bench_graph_latency" $v 16 3 $r; echo "graph|$r|$v|$(gfields)"; }; done
    want go && { run "$T/graph_latency" 16 3 $r; echo "graph|$r|go|$(gfields)"; }
    want java-zgc && { run "${JAVA[@]}" -Xmx4g GraphLatency 16 3 $r; echo "graph|$r|java-zgc|$(gfields)"; }
done
fi

if case_ lt; then
KEY=wall
echo "# large tree, 500 k small trees of depth 8 per thread: lt|big depth|threads|variant|wall s|cpu s|trees per s|rss MB|cycles (full) for SGCL"
SMALL=8; ITER=500000
ltline() { echo "lt|$1|$2|$3|$(field wall)|$(field cpu)|$(field trees/s)|$RSS|$(field cycles)${4:+ ($(field full))}|rss=${RSS}MB"; }
for big in 22 24; do for t in 1 4; do
    XMX=1g; [ $big -ge 24 ] && XMX=4g
    want sgcl && { v=sgcl; run "$BIN/bench_large_tree" $v $big $SMALL $ITER $t; ltline $big $t $v full; }
    for v in unique shared; do want $v && { run "$BIN/bench_large_tree" $v $big $SMALL $ITER $t; ltline $big $t $v; }; done
    want go && { run "$T/large_tree" $big $SMALL $ITER $t; ltline $big $t go; }
    want java-zgc && { run "${JAVA[@]}" -Xmx$XMX LargeTree $big $SMALL $ITER $t; ltline $big $t java-zgc; }
done; done
fi
rm -rf "$T"
