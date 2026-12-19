#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The build seat (DESIGN 1302, 1303, 1308, 1322, 1339, 1343, 1373): one runner builds for every package the tip of
conservative-stack with that package's files laid over it, in a directory of that package and configuration renamed to
one build path for the request, and hands over what it built; the requester runs it.

  python3 -I tools/build_seat.py --queue DIR --repo CHECKOUT --builds DIR [--tip-ref conservative-stack]
      [--wrapper CMD] [--max-jobs N] [--poll S] [--keep-hours H] [--min-free-gb G] [--no-idle-follow] [--once]

It serves the queue directory DIR one request at a time, in the order of arrival, a request of the coordinator's
"priority" (tools/build_request.py --priority) before the others. CHECKOUT is a checkout of the
repository (its main checkout or a worktree) whose submodules are filled: the runner reads the tip there (--tip-ref)
and the commits of the requests; it writes nothing into the repository. What the runner holds lies under --builds:
  bp/                     THE BUILD PATH: every build of the seat runs here, so every path a compiler, CMake, ninja or
                          a debug map writes down is under bp/ whatever directory is built; held only by a request
                          or a follow of the base
  bp.owner                while a directory is under the build path: its own name, the request, and the process group
                          of every run of the request (each run in a session of its own)
  base/tree, base/build/<P>/, base/state.json   THE BASE: the tree of the tip as committed, with a build directory for
                          every configuration P a package asked for, built in place under the build path; state.json
                          names its tip and per configuration the tip it was last built at whole, its targets, those
                          the tip lacked, and its last follow when that one failed, was stopped or was given up;
                          made in base.making/ and renamed (a start removes a making a dead runner left)
  dirs/<package>/<P>/<kind>/tree, build/<P>/, state.json   A DIRECTORY of a package and configuration P, made from
                          the base when the package first asks for P (kind package); for the other compositions over
                          its tip, each kind laid with its own alone (DESIGN 1373): from the base, kind tip (a
                          measurement's side A, with kept/, the programs it keeps) and kind old (the old code); from the
                          package's directory, kind aside (a compile time's two sides) and kind probe (a reviewer's,
                          removed after its request)
  git/                    the seat's own object store (a bare repository whose alternates name the repository's
                          objects): the compositions' trees and the requests' blobs
  rules-lint-src/<tree id>/  the tip's tools/rules_lint, from which the rules lint plugin is built
A directory's tree is a plain directory with a git directory of its own (git init; its objects the store's and the
repository's by alternates; its HEAD the tip it holds), never a worktree of the repository: nothing of it is in the
repository's worktree list. The former forms' directories (DESIGN 1322: packages/, scratch/; 1335: presets/,
integration/) are removed when a runner starts, each named with its size in the log, with their worktree entries.

THE FORM (DESIGN 1339, 1343). 1. One build path: the base is built in place under it, never a copy put in its place.
2. A directory for every package AND configuration, made from the base by the volume's copy-on-write (copy_tree: cp -c
on APFS, a reflink on Linux) when the package first asks for that configuration: its tree and that configuration's build
directory alone, times kept, so that the copy renamed to the build path compiles nothing and configures nothing; never a
configuration added into an existing directory (whose older files the base's newer objects would hide from ninja).
3. For a request the directory is renamed to the build path, the package's files are laid, it is built, run and handed
over, every process group of the request is ended and waited for, and the directory gets its name back.
4. A directory does not follow the tip: other packages' merges change nothing in it. It is made again from the base
only on the coordinator's request ("remake"), and removed at the package's end (a drop).
5. The base follows the tip lazily, per configuration: before a directory is made from it, and when the queue is empty
and the tip has moved (--no-idle-follow: only the first); the follow of an empty queue is given up at once when a
request arrives (its build stopped) and goes on at the next empty queue. It builds the library and the targets asked
for that the tip has, keeps going past a failure, and records a configuration built only after a build that ended ok;
a follow is the seat's step, never counted in a request's outcome (DESIGN 1327, round 1).
6. The build agent makes no merge and builds nothing for the gate.
The runner probes once at its start whether the volume of --builds clones and says which it uses; a volume that does
not gets full copies. No directory is made while the volume has less than --min-free-gb free (20): the request is
refused with a line.

A REQUEST CARRIES FILES, NOT A COMMIT (DESIGN 1319). tools/build_request.py makes the set itself from the asking
worktree against the package's base, the merge base of the worktree's HEAD with the tip: every file changed, added or
removed, committed or not, tracked or new (ignored files never, nor a submodule), snapshotted as git blobs into
<queue>/payload/<id>/objects when the request is made, so that no later edit reaches it. The request names the base
and per file its path, mode and blob, or that it is removed. The runner copies the blobs neither the store nor the
repository holds into the store (each written blob must have the id the request names) and removes the payload once
the request is answered.

THE COMPOSITION. The tip of a request is its directory's: the tip the directory was made at. A request whose base is
not in that tip (the package merged conservative-stack since its directory was made: its files are counted against
another base) is refused, naming both and the coordinator's remake: the seat never builds a mix. With "remake" (the
coordinator's) the package's directories of that configuration are removed and made again from the base, followed
first; a request of the tip's own branch remakes its directory by itself. A file the request carries that the
directory's tip changed since the base, the request's content not the tip's, is refused by name, never laid over; the
files of MERGED_FILES alone (DESIGN.md, the decisions log, which no build reads; owner, 2026-11-21) are merged three-way
with the tip's instead (git merge-file in the store: the base's blob, the tip's and the request's) and refused only on
a conflict, a removal or a change of mode on either side; the composition holds the merge, which a test reading the
file reads too, and --verify takes it as what the commit merged onto the tip holds (DESIGN 1525 point 7). The
composition is then a tree, the tip's with the request's files in place, made through a temporary index in the store
(read-tree, update-index, write-tree: no commit, no merge). The directory moves to it by `git read-tree -m -u <the
tree its index holds> <the composition>`, which writes only the files whose content differs, then points its HEAD at the
tip; a file whose content is already what the request needs is not written (its modification time stays, nothing is
rebuilt for it). The first lay of a made directory refreshes its index (a copy's index carries its origin's stat data).
The tree being laid is written down first: a lay a dead runner left half done is finished by `git read-tree --reset -u`.
A directory with local changes (a file that differs from its index, an untracked file that is not ignored), which only
the seat's own runs can leave there (a ctest, a test program, a tool's output), is put back before the files are laid:
first every untracked path removed (a read-only directory too), then every tracked file that still differs written
again from the index, each named in the answer (copy_put_back); ignored files stay.

A request: {"version", "branch", "base", "files", "source", "preset", "jobs", "targets", "hand", "runs",
"review_probe", "remake", "priority"}: every field's type and form is checked first (paths, blob ids, target and
program names, numbers), and a request that fails the check is refused with nothing done. A reviewer's probe
("review_probe": true; DESIGN 1329) is the package's branch with the reviewer's files laid over it, built in a
directory made from the package's for the request and removed after it: the package's own directory is not touched.
The other compositions of a request are built each in a directory of its own over the package's tip, kept until the
package's end or remake and laid with its kind of composition alone, so that the package's own directory keeps its
composition and none of them compiles another's files back (DESIGN 1373): a measurement's side A (the tip alone, or
with the package's benchmark sources the run names) in the tip directory, made from the base, which keeps the programs
it built; the old code (the tip with the package's test files) in the old directory, made from the base; a compile
time's two sides in the aside directory, made from the package's. A request with "scratch" (the separate copy of round
0) is refused with the reason.
The build directory is configured when it does not exist (with -DSGCL_TEST_SEAT_GUARD=ON: tests/seat_guard.h), with
--fresh when its preset's definition changed, re-configured when the set of tracked files changed (the tree globs its
test sources at configure time), when a build file changed (a CMakeLists.txt or *.cmake: the configure ninja would run
itself, run by the seat) or when the tip's plugin changed; the targets are built with the request's J through
--wrapper. Every configure the seat runs first removes <build>/tests/helpers/, so that every helper list there is one
the build files of this composition write (file(GENERATE) never removes a list it no longer writes). The build builds
only what the request names or its runs need, never every target: with nothing to build it configures and builds
nothing, and a request that names nothing to build or run is refused. The base builds, per configuration, the library
(BASE_TARGETS) and the targets of the request that makes or follows a directory, each where the tip's build graph has
it, so that a directory made from it has them (follow); never `all`, and nothing one request asked for shapes the work
of another's: what it built at a tip is recorded only to skip a second follow of the same targets at that tip, and a
follow to a new tip asks the library and the targets of the request at hand alone (DESIGN 1525 point 1).

ONE REQUEST, ONE CONFIGURATION (DESIGN 1524, 1525 points 2 to 6). A request whose targets name `all` is split by the
runner: in the package's directory, configured with the request's composition, the configurations are read from the
build graph (configurations: `ninja -t graph all`, which writes nothing): every build of the library the graph links,
NAME beside its NAME_tables as sgcl_add_library makes them, with every output `all` names that links it; the outputs
that link no build (a tool, googletest, a custom target and the files it makes, under the custom target's name) go with
the main configuration, the build of the library that `all` names itself and most outputs link, which comes last; before
it the variants by name, then the other builds `all` names itself by name. A graph with no such main build, or with an
output no target names, is refused at the split with its reason. The request leaves active/ for a record,
split/<id>.json, its answer's first step of kind split; its pieces are queued one at a time as single requests of their
own (an id of their own, the time of their queueing, "piece": {"of", "index", "count", "configuration", "last"}), each
naming its configuration's targets, the last also the request's other targets, hand-overs and runs; a piece is queued
once the one before it is answered ok, and no piece carries the request's "priority" (it brings the split step alone
forward), so a request of another package that arrives meanwhile is served before the next piece and waits for at most
one. After the last piece a step "nothing of all left" counts the edges a dry run of `all` would still run (0 when the
pieces covered it; edges_left_of_all leaves out a custom target's own output, run at every build); where it fails after
another request of the package was laid in its directory between the pieces, the answer names that request. At a piece
that fails the rest are cancelled, never queued, and the request is answered at once: its outcome, the pieces with their
configuration, outcome, times and units, "split" (configurations, built, failed, cancelled), the steps of every piece
marked with its configuration, "not_run" with the runs and hand-overs of a cancelled main configuration, and "merged"
and its note once. The asker gets this one answer under the request's id. A piece is withdrawn as any request (renamed
into done/, then answered: a piece found in done/ without its answer is never queued again, and answered by the seat
once it has stood there WITHDRAW_GRACE seconds); a drop of the package answers its record withdrawn.

The rules lint plugin every build loads is the tip's, never a package's: tools/rules_lint of the tip is exported by
`git archive` under <builds>/rules-lint-src/<its tree id>, and its own build.sh --plugin builds the plugin from there
into its cache, $TMPDIR/sgcl-rules-lint/, named by the hash of its sources; the configure gets that path as
SGCL_RULES_LINT_PLUGIN_PATH. A package that changes tools/rules_lint therefore changes no unit's command line; every
unit is rebuilt only when the tip's tools/rules_lint changes (the configure is then re-run).

Every compile and link of a build directory goes through a launcher (CMAKE_<LANG>_COMPILER_LAUNCHER,
CMAKE_<LANG>_LINKER_LAUNCHER) that records the CPU time of the compiler or linker it runs (wait4); the build
step's result gives the units compiled, the compilers' user and sys seconds, the links and their CPU, the CPU of
the whole build command, and the units by directory. Each run lies in a process group of its own under its time
cap: past the cap the group gets SIGTERM, five seconds later SIGKILL, and on any end of the run, the runner's own
errors included, SIGKILL again, so that nothing it started outlives it (a process that left the group with setsid()
escapes this). No failure of one request ends the runner: an error of the seat's own is answered as failed with
its type and message, the run's group ended.

THE SEAT BUILDS; THE REQUESTER RUNS (DESIGN 1308). A program a request names is handed over whole in
<queue>/handover/<id>/, a directory no later request changes, all of it clones of the files (cp -c on APFS: no disk
until a side changes):
  - the program, under the name the request gives it;
  - its helpers, in helpers/ (A-helpers/, old-helpers/ for the other compositions): the programs, plugins and
    directories it starts or loads by their place in the build directory, which the build files list in
    <build>/tests/helpers/<program>.txt (sgcl_test_helpers in tests/CMakeLists.txt), and the libraries of the
    build directory any of them links (their run paths pointed at helpers/ in the copy, which is signed again);
  - a copy of the directory's tree it was built from, tree/ (A-tree/, old-tree/), without .git and the ignored
    directories.
Every path into the build directory that the program or a helper has compiled in, in what the image loads (its
symbol table's strings, where a debug map names what it was built from, left out: embedded_paths), must be one of
these: a program naming another (a helper its build files do not list) is refused, and the whole hand-over with it,
never half given; so is a listed helper whose own edge a build would run now in this composition (not_current: a
dry run of ninja that never plans the regeneration of the build files). The debug information of a copy whose debug
map names objects of the build directory (macOS: the DWARF stays in the objects, which the build path holds only while
the request runs) is packed beside it at the hand-over, <copy>.dSYM, its DWARF file named after the copy (DESIGN 1343,
fix 4): the build's own dSYM where the build files made one, else dsymutil over the objects as they lie; a dsymutil that
cannot read every object refuses the hand-over (a dSYM with the program's UUID and without its lines would be taken
before the map by every reader that finds it). The answer's "handover": "dir", "compositions", and per program "path",
"tree", "helpers", "from" (the composition's git tree), "env" ({SGCL_TEST_SOURCE_DIR: tree, SGCL_TEST_HELPER_DIR:
helpers}: the tests read them before what their build compiled in, tests/source_root.h and tests/helper_path.h),
"command", which runs it so in its tree, and "debug_info" (what was packed). A program of the seat's build run without
the two variables anywhere but where it was built stops at its start with a line that says why and how
(tests/seat_guard.h): what it would read of the build path would be another directory's. handover.json in the
directory records the same. A directory is removed, before the next request is served, once it is older than
--keep-hours (24), or by a drop of its package.

  "hand": [P, ...]   the programs P built in the package's composition and handed over under their names

The kinds of run:
  old_code  {"kind": "old_code", "program": P, "filter": F, "files": [...], "revision": R, "run": false, "cap": s}
            the new tests on the old code: the tip with the package's test files laid over it (its files under
            tests/, or the named ones); with "revision" (a fix round's previous commit), the tip with the files of
            that revision (its difference against its merge base with the tip) and the test files over them. P built
            there, in the package's old directory (kept between its requests and rounds, laid with old code alone, so
            a check compiles what changed since the last one; DESIGN 1373), and handed over as old_P with its own
            helpers and tree, P of the package's composition as new_P; a
            build that fails says the new tests do not build on the old code. With "run", the seat also runs old_P
            (--gtest_filter=F, without --gtest_brief, so that the log keeps each test's `[ RUN      ]` line and a
            run a signal ends, its step's exit -N, names the test it ended in): a failing run is the expected outcome
            and the step is ok, a passing one is not
  measure   {"kind": "measure", "program": P, "files": [...], "cases": [{"name": n, "args": [...]}],
             "fields": [...], "runs": 2, "warmup": 1, "cap": s}
            P built on the tip alone (side A) and with the package's files (side B), handed over as A_P and B_P
            (names of one length in one directory, each with its helpers and tree). Side A is built in the package's
            tip directory, with the files the run names laid over the tip ("files": files of the request under
            benchmarks/, the package's benchmark sources; a path elsewhere refused; every measure run of a request
            names the same), and P kept there by the directory's tip, the configuration, P and those files' blobs:
            a later measurement of the same key is handed the kept program, cloned, without a build step; one kept
            program a program, the one of other files dropped (DESIGN 1373). With "cases", the seat also
            measures: each case run as one process per run under `env -i` and /usr/bin/time -l, interleaved A B A B
            after `warmup` discarded runs a side; a third pair when the two runs of a side differ by more than 2 % in
            a named field; the named fields (`name=value` tokens of the output, the last of each), maxrss and the
            load per run, B/A of the means. Each side runs in its own tree copy with SGCL_TEST_SOURCE_DIR and
            SGCL_TEST_HELPER_DIR set to that side's tree and helpers (the only variables under env -i), as its
            handed-over command runs it
  fuzz      {"kind": "fuzz", "harness": "tests/<m>/fuzz/x_fuzz.cpp", "cap": s}
            the harness built by tests/fuzz/run.sh's own build step in the directory's tree (SGCL_FUZZ_BUILD_ONLY=1,
            SGCL_FUZZ_BUILD_JOBS = the request's J, SGCL_BUILD_WRAPPER = --wrapper), the fuzz library's compiles
            through the meter (CMake takes CMAKE_<LANG>_COMPILER_LAUNCHER from the environment when it first
            configures build-fuzz/lib; the harness's own two compiles are not metered), handed over as x_fuzz; the
            requester runs it: SGCL_FUZZ_BINARY=<it> sh tests/fuzz/run.sh <harness> <seconds>. It needs no target of
            the build directory
  probe     {"kind": "probe", "name": "x", "source": "<text>", "flags": ["-DNAME=V", "-O2", "-g"], "cap": s}
            one source compiled with the build directory's compiler and flags (CMAKE_CXX_FLAGS and those of its
            build type, -std=c++20, -I<tree>), linked with the build directory's libsgcl_tables.a and libsgcl.a and
            the system frameworks, handed over as x; the requester runs it
  test      {"kind": "test", "program": P, "filter": F, "args": [...], "cap": s}
            the seat's own run of P, --gtest_filter=F --gtest_brief=1
  pages     {"kind": "pages", "pages": ["docs/....md", ...], "cap": s}
            the library and its tables built (PAGES_TARGETS: what run_blocks links the pages' programs against),
            then python3 -I tools/run_blocks.py <pages> --strict --build <the build directory> -j <J>
  check     {"kind": "check", "check": "rules_lint" | "coro_stack_spill" | "include_cleaner", "cap": s}
            one of the merge gate's checks that read a build directory, run by the seat in the package's, with the
            composition's own script and baseline, never the runner's. rules_lint and include_cleaner run after the
            configure, BEFORE the request's build:
            python3 tools/rules_lint.py -j J --memo <builds>/memo/rules_lint --memo-verify 16 --json <rows>, the
            merge gate's own form over the whole tree (DESIGN 1525 point 8): a partial run (--changed) checks no mark
            and leaves out the findings that depend on other units, so it passed what the gate refuses; the memo, the
            seat's, answers every unit whose inputs a former run read. The answer names what the gate would refuse
            for the package (a NEW row, a mark with no finding on its line), the package's files first ("refused",
            "refused_in_change", "refused_elsewhere"), never the tip's information rows;
            python3 -I tools/include_cleaner.py --check --changed <tip> --build <build> -j J. coro_stack_spill runs
            after the build of the library (sgcl): python3 -I tools/coro_stack_spill.py -j J <the library's objects
            of this composition, from ninja's graph, never a stale object another composition left>. A build that
            fails (a rules-lint finding of the tip's plugin in a library unit among the causes, named so in a note)
            lists the runs it left undone in "not_run". The base is the tip: the change read is the package's files
            (`git diff <tip>` in the directory's tree, whose files and index are the composition). The answer: the
            exit status, the counts of the summary line, "read" (units, objects or files) and "nothing_to_read" (the
            tool read nothing: told apart from 0 findings), the selection lines, the script's blob, and "output",
            the full output in the hand-over directory.
            The author's four checks that start a compiler over the headers (DESIGN 1468), none of them the gate's,
            run the same way after the configure, before the build, under the build wrapper:
            layout_asserts: python3 -I tools/layout_asserts.py <tree> --check with the --cxx and --cxx-flags of the
            ctest layout_asserts_check; out of date, the same script regenerates the asserts in a clone of sgcl/ and
            its tables beside the directory, and the difference is handed over (check-layout_asserts.patch, for git
            apply in the author's worktree);
            gcc_check: python3 -I tools/gcc_check.py --root <tree> -j J --memo <builds>/memo/gcc_check, every public
            header as the gate reads it, the memo answering a header whose unit's inputs a former run read;
            header_budget: python3 -I tools/header_budget.py --root <tree> --cxx <the ctest header_budget's> -j J
            --report <the headers under sgcl/ the change changes, those that include them, those of the rows it
            changes> (every checked header when it changes the tool or a line of the table that is no row; nothing
            to read without either), the rows with their budget in the answer;
            inline_audit: python3 -I tools/inline_audit.py <tree> <header> <list> for each changed header under sgcl/
            (one under detail/ that clang does not read alone through its module's umbrella), the lists handed over,
            the bodies RULES section 5 asks a reason for named. A run that gives no verdict of the tool's (the tool or
            its compiler missing, a status the tool does not give for one, its summary line missing, the cap) is not
            passed: "no_verdict" says why
  compile_time {"kind": "compile_time", "sources": ["sgcl/x.h", "src/y.cpp"], "cap": s}
            each header or unit named compiled with -ftime-trace on the tip alone, then on the package's
            composition, twice on each, one after the other, in one series: a header as a unit of its one
            #include with the build directory's compiler and flags (as a probe), a unit by its compile command
            in the build directory (ninja -t compdb) without its launcher, its dependency file, its precompiled
            header and the rules lint plugin. Per source and side the compiler's CPU (wait4), the frontend and
            backend of the trace, the least of the two; "line", the COMPILE: line of RULES section 10
  ctest     {"kind": "ctest", "name": "install_check", "cap": s}
            a ctest entry the composition's build files register (ctest --show-only=json-v1; any other name
            refused): the request's build builds what its command names in the build directory (a program, an
            object, and where it names the build directory itself, the files the install step copies from it); then
            the seat runs ctest -R '^name$' there under the cap, a build ctest starts itself at the request's J
            (CMAKE_BUILD_PARALLEL_LEVEL) through the meter; the answer gives the status and the output's tail

Two other actions:
  drop      {"action": "drop", "branch": B}: removes what the package owns (DESIGN 1343): its directories of every
            configuration and kind, the hand-over directories of its requests and the payloads of its answered ones;
            the answer lists what it removed and the kilobytes `du` counted there (a clone counts whole). A package
            the seat holds nothing of is answered ok with a note. The merge gate drops a package at its end
  hold      {"action": "hold", "branch": B, "cap": s}: the coordinator's: it runs nothing; no build starts until
            <queue>/release/<id> is written (tools/build_request.py --release ID) or the cap has passed; "released"
            says which
An "integration" request, the form of DESIGN 1335, is refused: the build agent builds nothing for the gate.

The queue directory (tools/build_request.py writes requests into it):
  incoming/<id>.json   a request; <id> begins with the time of its arrival in nanoseconds, so the names sort in
                       the order of arrival; a name beginning with '.' is a file still being written
  payload/<id>/        the request's blobs (a git object directory), written before the request
  active/<id>.json     the request being served (moved here by rename before any work)
  results/<id>.json    its result, written whole or not at all (a temporary file, fsync, rename)
  done/<id>.json       the request once answered
  split/<id>.json      a request for `all` being served in pieces: the request, its configurations, the piece in
                       flight or waiting and the pieces answered (written before the piece is queued)
  logs/<id>/           the full log of every step; logs/follow-<time>/ a follow of an empty queue
  handover/<id>/       what the request handed over
  release/<id>         the release of the hold <id>
  held.json            what the seat holds: the build path and its owner, the base and its configurations, every
                       directory with its package, configuration, kind, tip and last request, the copy mode and the
                       free space (tools/build_request.py --list adds the sizes and each package's hand-overs),
                       written after every request
  runner.lock          held (flock) for the runner's whole life: a second runner on the queue refuses to start
                       (status 3) and names the first's pid
A runner stopped by SIGTERM or SIGINT ends the run in flight (its process group, as at a cap), gives the build path
back, puts the request it was serving back into incoming/ under its own name, so it is first again, removes that
request's hand-over directory, and leaves with status 0: a restart loses no request, waiting or in flight. A runner
that finds the build path held when it starts (a runner killed by SIGKILL, a crash of the interpreter) ends the
process groups the owner file records (a group whose leader's id another program took since is not touched) and waits
for them, finishes a lay left half done, removes the git locks a killed git left, and renames the directory back by the
name its owner file and its state.json both give; names that disagree, or a directory of that name beside it, stop it
with a line (status 4): the coordinator decides. A request found in active/ is answered as failed with that reason,
never run again; its directory is laid again by the package's next request. A removal a dead runner left half done
is finished: every removal of a directory, a kept program or tree, or the base starts with a rename to a .removing-
name beside it, which the start removes whole. A directory without its state.json (a making a dead runner left half
done) is removed, and so is a kept program of a tip directory still under its .making- name.

The result (results/<id>.json): the request's fields, "outcome" ("ok", "failed" or "refused"), "reason",
"composition" (the directory's tip, the tip now, the base, the package, the directory, the git tree laid, "files" as
laid: per file its path, mode and blob, or "removed"), "directory_made", "directories_made", "remade", "notes",
"handover", and per step its name, kind, "ok", "exit", "seconds", "timed_out", "log" (the full log's path), "failing"
(the failing lines, at most 60) and the kind's own fields; a follow of the base the request waited for is a step of
kind follow.

Exit status: 0 after --once found the queue empty, or after a stop; 1 when the interpreter itself failed (the
request in flight is answered by the next runner); 2 for a bad setup (CHECKOUT not a git checkout, an empty submodule
there: external/googletest of a worktree, filled by rsync as RULES section 10 says); 3 when another runner holds the
queue; 4 when the build path is held and its names disagree.
"""
import difflib
import fcntl
import fnmatch
import hashlib
import json
import os
import pwd
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import time

VERSION = 3
KINDS = ('test', 'fuzz', 'old_code', 'measure', 'pages', 'probe', 'check', 'compile_time', 'ctest')
STOP = []   # set by SIGTERM or SIGINT: the run in flight is ended, its request put back, the runner leaves
DEFAULT_CAPS = {'test': 1800, 'fuzz': 3600, 'old_code': 1800, 'measure': 120, 'pages': 3600, 'probe': 600,
                'check': 3600, 'compile_time': 600, 'ctest': 900}
# The checks the merge gate runs over a package's build directory (.agent/handoff/int-scripts/merge_pkg.sh, steps 6,
# 10a, 10b), run by the seat with the composition's own script: the script, whether it runs under python3 -I as the
# gate runs it, the targets built before it (what it reads; rules_lint the configure's compile commands over the whole
# tree with the seat's memo, include_cleaner the configure's flags: both run before the request's build), and what it
# counts as read
CHECKS = {
    'rules_lint': {'script': 'tools/rules_lint.py', 'isolated': False, 'targets': [], 'reads': 'units'},
    'coro_stack_spill': {'script': 'tools/coro_stack_spill.py', 'isolated': True, 'targets': ['sgcl'],
                         'reads': 'objects'},
    'include_cleaner': {'script': 'tools/include_cleaner.py', 'isolated': True, 'targets': [], 'reads': 'files'},
    # The author's checks before READY that start a compiler over the tree's headers and read no build (DESIGN 1468):
    # each runs after the configure, before the request's build, in the package's directory, with the composition's
    # own script, table and baseline. None of them is the gate's: --verify --checks asks for the three above alone
    'layout_asserts': {'script': 'tools/layout_asserts.py', 'isolated': True, 'targets': [], 'reads': 'headers'},
    'gcc_check': {'script': 'tools/gcc_check.py', 'isolated': True, 'targets': [], 'reads': 'headers'},
    'header_budget': {'script': 'tools/header_budget.py', 'isolated': True, 'targets': [], 'reads': 'headers'},
    'inline_audit': {'script': 'tools/inline_audit.py', 'isolated': True, 'targets': [], 'reads': 'headers'},
}
AUTHOR_CHECKS = ('layout_asserts', 'gcc_check', 'header_budget', 'inline_audit')
# the ctest entries whose command names the compiler (and flags) a check takes: the tree's own rule for that tool
CHECK_CTEST = {'layout_asserts': 'layout_asserts_check', 'header_budget': 'header_budget'}
# what the header budget reads beside the headers: its tables and its script; a change of a row reads that row's
# header, any other change of them every header the table checks
BUDGET_TABLE = 'tools/header_budget.txt'
BUDGET_TABLES = 'tools/header_budget.d/'
BUDGET_KEYWORDS = ('check', 'inline', 'hot', 'flags', 'via')
# What the programs of the pages need built (DESIGN 1322): tools/run_blocks.py --build compiles each program itself
# and links it against the build directory's library and its tables, and builds nothing else there. A request of
# pages named no target before, and a build without a target builds every one (9022 units on the real tree)
PAGES_TARGETS = ['sgcl', 'sgcl_tables']
HEADER_SUFFIXES = ('.h', '.hpp', '.hxx', '.inc')
UNIT_SUFFIXES = ('.cpp', '.cc', '.cxx', '.mm')
BUILD_CAP = 4 * 3600
FAILING_MAX = 60
SYSTEM_LIBRARIES = ['-framework', 'Security', '-framework', 'CoreFoundation', '-framework', 'CoreServices',
                    '-framework', 'ImageIO', '-framework', 'CoreGraphics', '-framework', 'Accelerate',
                    '-framework', 'Foundation'] if sys.platform == 'darwin' else ['-lpthread', '-ldl']
METER_ENV = 'SGCL_SEAT_METER'
# The forms of the request's fields (tools/build_seat.py validate): a target, program, preset or field name; a
# branch; a path under tests/ or docs/ a run names; a probe's flag; a commit, tree or blob id; a file's mode
NAME = re.compile(r'[A-Za-z0-9_][A-Za-z0-9_.+-]*')
BRANCH = re.compile(r'[A-Za-z0-9_][A-Za-z0-9_./-]*')
TREE_PATH = re.compile(r'[A-Za-z0-9_][A-Za-z0-9_./+-]*')
PROBE_FLAG = re.compile(r'-D[A-Za-z_][A-Za-z0-9_]*(=[A-Za-z0-9_.+-]*)?|-O[0-3]|-g')
OBJECT_ID = re.compile(r'[0-9a-f]{40}')
FILE_MODES = ('100644', '100755', '120000')   # a file, an executable, a symbolic link: what a request may lay
GITLINK = '160000'
ZERO_ID = '0' * 40
# the environment a handed-over test program reads (tests/source_root.h, tests/helper_path.h)
SOURCE_ENV = 'SGCL_TEST_SOURCE_DIR'
HELPER_ENV = 'SGCL_TEST_HELPER_DIR'
# a payload whose request never arrived (the client ended between the two) is removed after this many seconds
PAYLOAD_ORPHAN_SECONDS = 3600
# The form of DESIGN 1339 and 1343: the one build path under --builds, its owner file beside it; the kinds of a
# package's directories of one configuration (its own composition; side A of its measurements, with the programs kept
# there, and its old code, each in a directory of its own made from the base, DESIGN 1373; a compile time's two sides;
# a reviewer's probe); the free space below which no directory is made (--min-free-gb); the directories of the former
# forms a start removes (DESIGN 1322: packages/, scratch/; DESIGN 1335: presets/, integration/)
BUILD_PATH = 'bp'
DIRECTORY_KINDS = ('package', 'tip', 'old', 'aside', 'probe')
FROM_BASE = ('tip', 'old')   # the kinds made from the base; the others from the package's directory
REMOVING = '.removing-'      # the name a removal starts with (remove_directory); a start finishes one (recover)
SIDE_A = 'build on the tip alone (side A)'   # the name of side A's step, built or kept
MIN_FREE_GB = 20
LEGACY_DIRS = ('packages', 'presets', 'integration', 'scratch')
# What the base builds in every configuration it follows, beside what the requests of that configuration asked for
# and the tip has: the library, which nearly every request builds, so that a directory made at a first request that
# names no target (a check, a compile time, a fuzz harness) compiles no unit of it later (DESIGN 1327, round 1)
BASE_TARGETS = ('sgcl',)
# The target that names every target of a build directory (CMake's Ninja generator). The base never builds it, nor any
# target one request named for another request (DESIGN 1525 point 1); a request naming it is split by the runner into
# the build directory's configurations, one single request each, served one at a time among the other packages'
# requests (split_all, advance_splits), the main configuration last (DESIGN 1524, 1525)
ALL_TARGET = 'all'
# The files a request may carry where the directory's tip changed them too since its base, merged three-way with the
# tip's and refused only on a conflict, every other such file refused as before: a closed list of files no build or
# check of the seat reads (DESIGN 1524 point 6, 1525 point 7; the owner, 2026-11-21); no test reads DESIGN.md
# either, since the compress tests that measured sizes on it read tests/compress/data/ (DESIGN 1527)
MERGED_FILES = ('DESIGN.md',)
# the units a run of the rules lint answered from the seat's memo that it runs again and compares, as the merge gate's
# run does (merge_pkg.sh: --memo-verify 16): an output that differs drops the memo and the run exits 2, no verdict
RULES_LINT_MEMO_VERIFY = 16
# a piece of a split request found in done/ without its answer is being withdrawn by a client, which sets the file's
# time and writes the answer right after its rename; once the file's time is this many seconds old the client is taken
# for dead and the seat answers the piece withdrawn itself
WITHDRAW_GRACE = 60
# set by the runner while a directory is under the build path: run_capped hands it the process group of every run it
# starts, which the runner records with the build path's owner and ends before the directory leaves it
GROUP_HOOK = []


# The launcher every compile and link of a seat's build directory goes through. Without SGCL_SEAT_METER (a build
# of the directory by hand) it only runs the command.
METER_SOURCE = r'''# SGCL build seat: the compile and link launcher (written by tools/build_seat.py, DESIGN 1303)
import json, os, sys
kind, argv = sys.argv[1], sys.argv[2:]
path = os.environ.get('SGCL_SEAT_METER')
if not path:
    os.execvp(argv[0], argv)
pid = os.posix_spawnp(argv[0], argv, os.environ)
_, status, ru = os.wait4(pid, 0)
code = os.waitstatus_to_exitcode(status)
out = argv[argv.index('-o') + 1] if '-o' in argv[:-1] else ''
line = json.dumps({'kind': kind, 'user': ru.ru_utime, 'sys': ru.ru_stime, 'rc': code, 'out': out}) + '\n'
fd = os.open(path, os.O_WRONLY | os.O_APPEND | os.O_CREAT, 0o644)
os.write(fd, line.encode())
os.close(fd)
sys.exit(code if code >= 0 else 128 - code)
'''


class Refused(Exception):
    pass


def write_whole(path, obj):
    """Writes JSON to path whole or not at all: a temporary file beside it, fsync, rename, fsync of the dir."""
    d = os.path.dirname(path)
    tmp = os.path.join(d, '.tmp-%s-%d' % (os.path.basename(path), os.getpid()))
    data = (json.dumps(obj, indent=1, sort_keys=True) + '\n').encode()
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o644)
    try:
        if os.environ.get('SGCL_BUILD_SEAT_TEST_DIE_IN_WRITE') == '1' and '/results/' in path:
            os.write(fd, data[:len(data) // 2])   # the test of a result never half written: die mid-write
            os._exit(9)
        os.write(fd, data)
        os.fsync(fd)
    finally:
        os.close(fd)
    os.replace(tmp, path)
    dfd = os.open(d, os.O_RDONLY)
    try:
        os.fsync(dfd)
    finally:
        os.close(dfd)


def queue_dirs(queue):
    return {k: os.path.join(queue, k) for k in ('incoming', 'active', 'results', 'done', 'logs', 'handover',
                                                'release', 'payload', 'split')}


def make_queue(queue):
    for d in queue_dirs(queue).values():
        os.makedirs(d, exist_ok=True)


def git_env(env=None):
    """The environment every git the runner and the client start runs in: the C locale, so that what git writes in
    words is in English whatever the machine's language (the reason a `git worktree add` locks its entry with, which
    unlock_copies reads; the messages of a refusal)."""
    env = dict(os.environ if env is None else env, LC_ALL='C')
    env.pop('LANGUAGE', None)
    return env


def git(tree, *args, check=True, env=None, data=None):
    r = subprocess.run(['git', '-C', tree] + list(args), capture_output=True, text=data is None or
                       isinstance(data, str), env=git_env(env), input=data)
    if check and r.returncode != 0:
        err = r.stderr if isinstance(r.stderr, str) else r.stderr.decode(errors='replace')
        raise Refused('git %s: %s' % (' '.join(args[:3]), err.strip()[:500]))
    return r.stdout


def remove_tree(path):
    """A directory removed whole, also when a run left a directory in it without write or search permission (each
    such directory made u+rwx first, never through a symbolic link); a link or a file is unlinked. Raises OSError when
    something still cannot be removed."""
    if os.path.islink(path) or not os.path.isdir(path):
        if os.path.lexists(path):
            os.unlink(path)
        return

    def opened(d):
        mode = os.lstat(d).st_mode
        if (mode & 0o700) != 0o700:
            os.chmod(d, mode | 0o700)
    opened(path)
    for root, dirs, _ in os.walk(path):   # followlinks=False: a link to a directory is listed, never entered
        for d in dirs:
            full = os.path.join(root, d)
            if not os.path.islink(full):
                opened(full)
    shutil.rmtree(path)


def package_id_part(branch):
    """The part of a request's id that names its package (tools/build_request.py's make_id): the branch, every
    character but a letter, a digit and '._-' written '_', at most 60."""
    return ''.join(c if c.isalnum() or c in '._-' else '_' for c in branch)[:60]


def rid_package(rid):
    """The package part of a request's id, <time>-<package>-<pid>; None for a name of another form."""
    head, _, rest = rid.partition('-')
    part, _, pid = rest.rpartition('-')
    return part if head.isdigit() and pid.isdigit() and part else None


def tree_path_ok(path):
    """A path a request may lay: relative, no '.', '..', empty or .git component, no control character."""
    return isinstance(path, str) and 0 < len(path) < 4096 and not path.startswith('/') and \
        not re.search(r'[\x00-\x1f\x7f]', path) and all(c not in ('', '.', '..', '.git') for c in path.split('/'))


def measure_file_problem(path):
    """Why a file named for side A of a measurement (--measure-file, the run's "files") is no such file, or None.
    Side A is the tip's library with the package's benchmark sources (DESIGN 1373): only a path under benchmarks/ is
    laid there; a library source, a header, a test or a build file elsewhere would make side A the package."""
    if not isinstance(path, str) or not TREE_PATH.fullmatch(path) or '..' in path.split('/'):
        return '%r is not a path inside the tree' % (path,)
    if not path.startswith('benchmarks/'):
        return ('%s is not under benchmarks/: side A is the tip\'s library with the package\'s benchmark sources, '
                'and a file elsewhere (a library source, a header, a test, a build file) would make side A the '
                'package' % path)
    return None


def kept_key(tip, preset, program, files):
    """The key a program of side A is kept by (DESIGN 1373): the tip directory's tip, the configuration, the program
    and the benchmark files laid over the tip (each path with its mode and blob, or removed)."""
    rows = [[p, e.get('mode'), e.get('blob'), bool(e.get('removed'))] for p, e in sorted(files.items())]
    return hashlib.sha256(json.dumps([tip, preset, program, rows]).encode()).hexdigest()[:40]


def diff_tree(repo, a, b):
    """{path: (mode, blob), or None where b removes it} of what b changes against a (git diff-tree -r --no-renames),
    submodules (gitlinks) left out: no request lays one."""
    out = git(repo, 'diff-tree', '-r', '--no-renames', '-z', a, b)
    parts = out.split('\0')
    changes, k = {}, 0
    while k + 1 < len(parts):
        head, path = parts[k], parts[k + 1]
        k += 2
        if not head.startswith(':'):
            continue
        _, dmode, _, dsha, status = head[1:].split(' ')
        if dmode == GITLINK or head[1:].startswith(GITLINK):
            continue
        changes[path] = None if status.startswith('D') else (dmode, dsha)
    return changes


def file_entry(path, change):
    """A file of a request from a diff_tree change."""
    return {'path': path, 'removed': True} if change is None else {'path': path, 'mode': change[0], 'blob': change[1]}


def entry_state(entry):
    return None if entry.get('removed') else (entry['mode'], entry['blob'])


def du_kb(path):
    """The kilobytes `du -sk` counts under path (a clone counts whole: APFS shares its blocks), 0 when gone."""
    if not os.path.exists(path):
        return 0
    r = subprocess.run(['du', '-sk', path], capture_output=True, text=True)
    try:
        return int(r.stdout.split()[0])
    except (IndexError, ValueError):
        return 0


def load():
    return round(os.getloadavg()[0], 1)


def failing_lines(text, patterns, after=0):
    rx = re.compile(patterns)
    lines = text.splitlines()
    out = []
    for i, line in enumerate(lines):
        if rx.search(line):
            out.extend(lines[i:i + 1 + after])
            if len(out) >= FAILING_MAX:
                break
    return out[:FAILING_MAX]


def run_capped(cmd, log, cap, cwd=None, env=None, interrupt=None):
    """Runs cmd in a process session and group of its own (handed to GROUP_HOOK, which records it), output to log;
    past cap seconds, or when interrupt() answers true (checked about once a second), the group is ended. Returns
    (exit code, seconds, timed out or interrupted, rusage of the command and its waited descendants)."""
    start = time.monotonic()
    if STOP:
        with open(log, 'ab') as f:
            f.write(b'build_seat: STOPPED: the runner was asked to stop before this command\n')
        return 143, 0.0, True, None
    with open(log, 'ab') as f:
        f.write(('$ %s\n' % ' '.join(shlex.quote(c) for c in cmd)).encode())
        f.flush()
        try:
            p = subprocess.Popen(cmd, cwd=cwd, env=env, stdout=f, stderr=subprocess.STDOUT,
                                 stdin=subprocess.DEVNULL, start_new_session=True)
        except OSError as e:
            f.write(('build_seat: cannot start: %s\n' % e).encode())
            return 127, 0.0, False, None
    for hook in GROUP_HOOK:
        hook(p.pid)
    timed_out = interrupted = False
    term_at = None
    checked = start
    try:
        while True:
            pid, status, ru = os.wait4(p.pid, os.WNOHANG)
            if pid:
                break
            now = time.monotonic()
            if interrupt is not None and not timed_out and now - checked >= 1.0:
                checked = now
                interrupted = bool(interrupt())
            if not timed_out and (STOP or interrupted or (cap is not None and now - start > cap)):
                timed_out = True
                term_at = now
                kill_group(p.pid, signal.SIGTERM)
            elif timed_out and now - term_at > 5:
                kill_group(p.pid, signal.SIGKILL)
            time.sleep(0.1)
    finally:
        kill_group(p.pid, signal.SIGKILL)   # whatever the run started and left behind in its group, on any exit
    p.returncode = os.waitstatus_to_exitcode(status)
    seconds = round(time.monotonic() - start, 2)
    if timed_out:
        with open(log, 'ab') as f:
            f.write(('build_seat: STOPPED: the runner was asked to stop\n' if STOP else
                     'build_seat: INTERRUPTED: given up for a request\n' if interrupted else
                     'build_seat: TIMEOUT: ended after the cap of %s s\n' % cap).encode())
    return p.returncode, seconds, timed_out, ru


def kill_group(pgid, sig):
    try:
        os.killpg(pgid, sig)
    except (ProcessLookupError, PermissionError):
        pass


def processes():
    """[(pid, pgid, start time as ps prints it)] of every process of the machine (ps -A -o pid,pgid,lstart)."""
    r = subprocess.run(['ps', '-A', '-o', 'pid=', '-o', 'pgid=', '-o', 'lstart='], capture_output=True, text=True,
                       env=dict(os.environ, LC_ALL='C'))
    out = []
    for line in r.stdout.splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0].isdigit() and parts[1].isdigit():
            out.append((int(parts[0]), int(parts[1]), parts[2].strip()))
    return out


def process_start(pid):
    """The start time of the process pid as ps prints it, '' when it is gone."""
    return next((t for p, _, t in processes() if p == pid), '')


def group_alive(pgid):
    try:
        os.killpg(pgid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True


def group_is_ours(pgid, started):
    """Whether the process group pgid is still the one a run of the seat started, its leader recorded with the
    start time started: no member left, or its leader alive with that start time, or its leader gone and members
    left (a group's id is never given to a new process while the group has members, POSIX). A leader of that id with
    another start time is another program's group: never touched."""
    leader = [t for p, g, t in processes() if p == pgid and g == pgid]
    return not leader or not started or leader[0] == started


def read_state(home, whole=False):
    """A directory's state.json (or, with whole, the JSON file home itself) as a dict, {} when it does not read."""
    path = home if whole else os.path.join(home, 'state.json')
    try:
        with open(path) as f:
            st = json.load(f)
        return st if isinstance(st, dict) else {}
    except (OSError, ValueError):
        return {}


def repo_objects(repo):
    """The object directory of the repository (of its common git directory: a linked worktree's too)."""
    common = git(repo, 'rev-parse', '--git-common-dir').strip()
    return os.path.join(os.path.abspath(os.path.join(repo, common)), 'objects')


def copy_tree(src, dst, mode, probe=False):
    """src (a file or a directory) copied to dst, which must not exist, times and links kept: the one platform
    branch of the form (DESIGN 1343). mode 'clone': copy-on-write, each file sharing its blocks with src until
    written (macOS: cp -c, clonefile(2) on APFS; Linux: cp --reflink=always, btrfs and XFS); 'copy': a full copy
    (cp -p -R; cp -a). Windows: shutil.copytree, whose copies go through CopyFile2, which Windows 11 24H2 block-clones
    on a Dev Drive (ReFS) by itself; whether it did is not told, so the probe answers 'copy' there (UNTESTED: written
    from the platform's documentation). True when the copy is whole; a failed one is removed."""
    if sys.platform == 'win32':
        if probe:
            return False
        try:
            if os.path.isdir(src):
                shutil.copytree(src, dst, symlinks=True)
            else:
                shutil.copy2(src, dst)
            return True
        except OSError:
            shutil.rmtree(dst, ignore_errors=True)
            return False
    if sys.platform == 'darwin':
        cmd = ['cp', '-c', '-p', '-R'] if mode == 'clone' else ['cp', '-p', '-R']
    else:
        cmd = ['cp', '-a', '--reflink=always'] if mode == 'clone' else ['cp', '-a']
    r = subprocess.run(cmd + [src, dst], capture_output=True, text=True)
    if r.returncode != 0:
        if not probe:
            print('build_seat: %s: %s' % (' '.join(cmd[:2]), r.stderr.strip()[:300]), file=sys.stderr)
        try:
            remove_tree(dst)
        except OSError:
            pass
        return False
    return True


def pack_debug_info(orig, copy, prefixes):
    """The debug information of a handed-over copy packed beside it, copy.dSYM, when the original's debug map names
    objects of the build directory (macOS: the DWARF stays in the objects, which the build path holds only while the
    request runs; DESIGN 1343 fix 4). A dSYM the build files made beside the original is taken as it is; else
    dsymutil makes one from the objects as they lie at the hand-over. The DWARF file inside is named after the copy,
    where a reader looks for it. A dsymutil that cannot read every object of the map refuses the hand-over: such a dSYM
    would carry the program's UUID without its lines, and a reader that finds it takes it before the map. Returns
    what was packed, None when the copy needs nothing."""
    if sys.platform != 'darwin':
        return None
    mapped = [o for o, _ in debug_map(orig) if under(o.split('(', 1)[0], prefixes)]
    if not mapped:
        return None
    out = copy + '.dSYM'
    if os.path.isdir(out):
        remove_tree(out)
    if os.path.isdir(orig + '.dSYM'):
        clone_copy(orig + '.dSYM', out)
        how = 'the build\'s own dSYM'
    else:
        r = subprocess.run(['dsymutil', orig, '-o', out], capture_output=True, text=True)
        bad = [l for l in (r.stderr + r.stdout).splitlines()
               if 'unable to open object file' in l or 'timestamp mismatch' in l or 'No such file' in l]
        if r.returncode != 0 or bad:
            if os.path.isdir(out):
                remove_tree(out)
            raise Refused('dsymutil of %s did not read every object of its debug map (%s): not handed over' % (
                os.path.basename(orig), '; '.join(bad[:3]) or (r.stderr or r.stdout).strip()[:300]))
        how = 'dsymutil'
    dwarf = os.path.join(out, 'Contents', 'Resources', 'DWARF')
    names = os.listdir(dwarf) if os.path.isdir(dwarf) else []
    want = os.path.basename(copy)
    if len(names) == 1 and names[0] != want:
        os.rename(os.path.join(dwarf, names[0]), os.path.join(dwarf, want))
    return {'copy': os.path.basename(copy), 'dsym': out, 'objects': len(mapped), 'from': how}


class Runner:
    def __init__(self, queue, repo, builds, tip_ref, wrapper, max_jobs, poll, keep_hours=24.0,
                 min_free_gb=MIN_FREE_GB, idle_follow=True):
        self.queue = os.path.abspath(queue)
        self.dirs = queue_dirs(self.queue)
        self.repo = os.path.abspath(repo)
        self.builds = os.path.abspath(builds)
        # the form of DESIGN 1339 and 1343: one build path, the base built in place under it, a directory per package,
        # configuration and kind made from it, renamed to the build path for a request
        self.bp = os.path.join(self.builds, BUILD_PATH)
        self.owner_path = os.path.join(self.builds, BUILD_PATH + '.owner')
        self.base = os.path.join(self.builds, 'base')
        self.dirs_root = os.path.join(self.builds, 'dirs')
        self.store = os.path.join(self.builds, 'git')
        self.tip_ref = tip_ref
        self.wrapper = wrapper
        self.max_jobs = max_jobs
        self.poll = poll
        self.meter = os.path.join(self.builds, 'build_seat_meter.py')
        self.held_path = os.path.join(self.queue, 'held.json')
        self.keep_hours = keep_hours
        self.min_free_gb = min_free_gb
        self.idle_follow = idle_follow
        self.copy_mode = None   # 'clone' or 'copy', probed at the start (probe_copy)
        self.tree = None        # the build path's tree while a directory is under it, else None
        self.home = None        # the build path while a directory is under it, else None
        self.entered = None     # the name of the directory under the build path
        self.groups = []        # the process groups of the runs since the directory was renamed in
        self.logdir = None

    # --- the queue ---------------------------------------------------------------------------------------------

    def lock(self):
        self.lock_fd = os.open(os.path.join(self.queue, 'runner.lock'), os.O_RDWR | os.O_CREAT, 0o644)
        try:
            fcntl.flock(self.lock_fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            other = os.pread(self.lock_fd, 64, 0).decode(errors='replace').strip()
            print('build_seat: another runner serves %s (pid %s)' % (self.queue, other or '?'), file=sys.stderr)
            sys.exit(3)
        os.ftruncate(self.lock_fd, 0)
        os.pwrite(self.lock_fd, ('%d\n' % os.getpid()).encode(), 0)

    def recover(self):
        """A start: the build path given back to its directory (recover_build_path), every request a dead runner
        left in active/ answered as failed, the former forms' directories removed (migrate), a removal a dead runner
        left half done finished (finish_removals), a directory, a base or a base's making (base.making/) a dead runner
        left half made removed."""
        self.recover_build_path()
        for name in sorted(os.listdir(self.dirs['results'])):
            if name.startswith('.tmp-'):
                os.remove(os.path.join(self.dirs['results'], name))
        for name in sorted(os.listdir(self.dirs['active'])):
            if not name.endswith('.json'):
                continue
            rid = name[:-5]
            path = os.path.join(self.dirs['active'], name)
            if os.path.exists(os.path.join(self.dirs['split'], name)):
                # a request for all whose split was recorded before the runner died: its record carries it on
                # (advance_splits queues its piece again where the piece is not in the queue)
                os.remove(path)
                shutil.rmtree(os.path.join(self.dirs['payload'], rid), ignore_errors=True)
                continue
            try:
                with open(path) as f:
                    req = json.load(f)
                if not isinstance(req, dict):
                    req = {}
            except (OSError, ValueError):
                req = {}
            result = self.result_head(rid, req)
            result.update(outcome='failed', finished=time.time(),
                          reason='the runner ended while serving this request; it was not run again. The start ended '
                                 'its runs and gave the build path back to its directory, which the package\'s next '
                                 'request lays again')
            write_whole(os.path.join(self.dirs['results'], rid + '.json'), result)
            os.replace(path, os.path.join(self.dirs['done'], name))
            shutil.rmtree(os.path.join(self.dirs['payload'], rid), ignore_errors=True)
            print('build_seat: %s answered as failed: in flight when a runner died' % rid, file=sys.stderr)
        self.migrate()
        # a removal a dead runner left half done (a REMOVING name): finished first, so that nothing below takes a
        # half directory, kept program or base for whole (DESIGN 1373, round 1)
        self.finish_removals()
        # a directory whose making a dead runner left half done (no state.json: it is written last): removed whole;
        # so is a reviewer's probe a dead runner did not remove after its request
        for home in self.all_directories(with_state=False):
            if os.path.basename(home) == 'probe':
                kb = du_kb(home)
                self.remove_directory(home)
                print('build_seat: %s removed (%d KB): a reviewer\'s probe a dead runner left' % (home, kb),
                      file=sys.stderr)
            elif not os.path.exists(os.path.join(home, 'state.json')):
                kb = du_kb(home)
                self.remove_directory(home)
                print('build_seat: %s removed (%d KB): its making was left half done' % (home, kb),
                      file=sys.stderr)
        # a program of side A whose keeping a dead runner left half done (kept/.making-*, DESIGN 1373): removed; the
        # next measurement of it builds it in the tip directory and keeps it
        for home in self.all_directories():
            kept = os.path.join(home, 'kept')
            if os.path.basename(home) != 'tip' or not os.path.isdir(kept) or os.path.islink(kept):
                continue
            for name in sorted(os.listdir(kept)):
                if name.startswith('.making-'):
                    self.remove_directory(os.path.join(kept, name))
                    print('build_seat: %s removed: a kept program\'s making was left half done' % os.path.join(
                        kept, name), file=sys.stderr)
        if os.path.isdir(self.base) and not os.path.exists(os.path.join(self.base, 'state.json')):
            self.remove_directory(self.base)
            print('build_seat: the base %s removed: its making was left half done' % self.base, file=sys.stderr)
        # the base is made in base.making/ and renamed: one a dead runner left is removed whole (round 1, D3)
        if os.path.lexists(self.base + '.making'):
            kb = du_kb(self.base + '.making')
            remove_tree(self.base + '.making')
            print('build_seat: %s removed (%d KB): the making of the base was left half done' % (
                self.base + '.making', kb), file=sys.stderr)

    def migrate(self):
        """The first start after the form of DESIGN 1322 (a copy per package, packages/<branch>/) or of 1335 (a copy
        per preset, presets/<preset>/; integration/): each directory of theirs removed, named with its size in the
        log, and the worktree entry of each copy removed by its name. Nothing of them is built from."""
        found = False
        for name in LEGACY_DIRS:
            old = os.path.join(self.builds, name)
            if not os.path.isdir(old):
                continue
            found = True
            homes = [old] if name in ('integration', 'scratch') else \
                [os.path.join(old, n) for n in sorted(os.listdir(old))]
            for home in homes:
                kb = du_kb(home)
                try:
                    remove_tree(home)
                except OSError as e:
                    print('build_seat: %s not removed whole: %s' % (home, e), file=sys.stderr)
                self.forget_copy(os.path.join(home, 'tree'))
                print('build_seat: migration: %s of a former form removed (%d KB by du; DESIGN 1343)' % (home, kb),
                      file=sys.stderr)
            if os.path.isdir(old) and not os.listdir(old):
                os.rmdir(old)
        for path, _ in self.own_copies():   # an entry whose directory was elsewhere under --builds
            found = True
            kb = du_kb(path)
            if os.path.lexists(path):
                try:
                    remove_tree(path)
                except OSError as e:
                    print('build_seat: %s not removed whole: %s' % (path, e), file=sys.stderr)
            self.forget_copy(path)
            print('build_seat: migration: the worktree %s of a former form removed (%d KB by du)' % (path, kb),
                  file=sys.stderr)
        return found

    def own_copies(self):
        """The worktree entries of the repository whose path lies under --builds (the copies of the former forms,
        each a `git worktree`): [(path, whether its directory is there)]. The form of DESIGN 1343 makes none."""
        root = os.path.realpath(self.builds) + os.sep
        out = git(self.repo, 'worktree', 'list', '--porcelain', check=False)
        found = []
        for block in out.split('\n\n'):
            path = next((l[9:] for l in block.splitlines() if l.startswith('worktree ')), None)
            if path and os.path.realpath(path).startswith(root):
                found.append((path, os.path.isdir(path)))
        return found

    def forget_copy(self, tree):
        """The worktree entry of one copy of a former form removed by its name (`git worktree remove`, forced twice
        so that a locked one goes too), its directory gone or not: never `git worktree prune`, which prunes every
        stale entry of the repository, the coordinator's and the agents' among them."""
        for path, _ in self.own_copies():
            if os.path.realpath(path) == os.path.realpath(tree):
                git(self.repo, 'worktree', 'unlock', path, check=False)
                git(self.repo, 'worktree', 'remove', '--force', '--force', path, check=False)

    def waiting(self):
        return sorted(n for n in os.listdir(self.dirs['incoming']) if n.endswith('.json') and not n.startswith('.'))

    def serve_forever(self, once):
        self.write_held()
        while True:
            self.advance_splits()
            names = self.waiting()
            if STOP:
                return
            if not names:
                # the queue is empty: the base follows the tip if it moved (DESIGN 1343), each of its configurations,
                # given up at once when a request arrives
                if self.idle_follow and not once:
                    self.follow_idle()
                    if STOP:
                        return
                    if self.waiting():
                        continue
                if once:
                    return
                time.sleep(self.poll)
                continue
            name = self.next_request(names)
            rid = name[:-5]
            self.prune()
            active = os.path.join(self.dirs['active'], name)
            try:
                os.replace(os.path.join(self.dirs['incoming'], name), active)
            except FileNotFoundError:
                continue   # withdrawn by its maker since it was listed (tools/build_request.py --withdraw, DESIGN 1373)
            try:
                with open(active) as f:
                    req = json.load(f)
                if not isinstance(req, dict):
                    raise ValueError('not a JSON object')
            except (OSError, ValueError) as e:
                req = None
                result = self.result_head(rid, {})
                result.update(outcome='refused', reason='the request does not read: %s' % e, finished=time.time())
            if req is not None:
                result = self.serve(rid, req)
                if result.get('split_queued'):
                    # a request for all, split (split_all): its record and its first piece are queued; it is
                    # answered by advance_splits once its pieces are, never here
                    os.remove(active)
                    shutil.rmtree(os.path.join(self.dirs['payload'], rid), ignore_errors=True)
                    self.write_held()
                    continue
                if STOP:
                    # a stop (SIGTERM, SIGINT) while serving: the request goes back to the head of the queue whole,
                    # payload and all, to be served from the start by the next runner; nothing of this attempt is
                    # its answer
                    shutil.rmtree(os.path.join(self.dirs['handover'], rid), ignore_errors=True)
                    os.replace(active, os.path.join(self.dirs['incoming'], name))
                    return
            write_whole(os.path.join(self.dirs['results'], rid + '.json'), result)
            os.replace(active, os.path.join(self.dirs['done'], name))
            shutil.rmtree(os.path.join(self.dirs['payload'], rid), ignore_errors=True)
            self.write_held()

    def next_request(self, names):
        """The oldest waiting request the coordinator asked first ("priority": tools/build_request.py --priority, the
        merge gate's), else the oldest: the order of arrival among each kind (round 1, point 4). One that does not
        read is taken in its turn, and refused then."""
        for name in names:
            try:
                with open(os.path.join(self.dirs['incoming'], name)) as f:
                    if json.load(f).get('priority') is True:
                        return name
            except (OSError, ValueError, AttributeError):
                continue
        return names[0]

    def result_head(self, rid, req):
        head = {'version': VERSION, 'id': rid, 'action': req.get('action', 'build'), 'branch': req.get('branch'),
                'base': req.get('base'), 'preset': req.get('preset'), 'jobs': req.get('jobs'),
                'review_probe': bool(req.get('review_probe')), 'remake': bool(req.get('remake')),
                'priority': req.get('priority') is True,
                'started': time.time(), 'steps': []}
        if isinstance(req.get('piece'), dict):   # a piece of a request for all names it (DESIGN 1525)
            head['piece'] = req['piece']
        return head

    def prune(self):
        """Before every request: the hand-over directory of an answered request once it is older than
        --keep-hours, one a request ended before recording, and a payload whose request never arrived."""
        now = time.time()
        for rid in os.listdir(self.dirs['handover']):
            d = os.path.join(self.dirs['handover'], rid)
            try:
                with open(os.path.join(d, 'handover.json')) as f:
                    meta = json.load(f)
            except (OSError, ValueError):
                meta = None
            if meta is None:
                if not os.path.exists(os.path.join(self.dirs['active'], rid + '.json')):
                    shutil.rmtree(d, ignore_errors=True)   # a request ended before its hand-over was recorded
                continue
            if now - meta.get('created', 0) > self.keep_hours * 3600:
                shutil.rmtree(d, ignore_errors=True)
        for rid in os.listdir(self.dirs['payload']):
            d = os.path.join(self.dirs['payload'], rid)
            waiting = any(os.path.exists(os.path.join(self.dirs[k], rid + '.json')) for k in ('incoming', 'active'))
            try:
                old = now - os.stat(d).st_mtime > PAYLOAD_ORPHAN_SECONDS
            except OSError:
                continue
            if not waiting and (old or os.path.exists(os.path.join(self.dirs['done'], rid + '.json'))):
                shutil.rmtree(d, ignore_errors=True)

    # --- what the seat holds -------------------------------------------------------------------------------------

    def write_held(self):
        """<queue>/held.json: the build path and whose directory it holds, the base and its configurations, every
        directory of a package with its configuration, kind, tip and what it holds, the copy mode and free space."""
        directories = []
        for home in self.all_directories():
            st = read_state(home)
            st['dir'] = home
            directories.append(st)
        held = {'builds': self.builds, 'repo': self.repo, 'updated': time.time(), 'build_path': self.bp,
                'copy_mode': self.copy_mode, 'min_free_gb': self.min_free_gb,
                'free_gb': round(shutil.disk_usage(self.builds).free / 2 ** 30, 1),
                'base': dict(read_state(self.base), dir=self.base) if os.path.isdir(self.base) else None,
                'directories': directories}
        if os.path.exists(self.owner_path):
            held['build_path_owner'] = read_state(self.owner_path, whole=True)
        write_whole(self.held_path, held)

    # --- the directories ---------------------------------------------------------------------------------------

    def directory(self, branch, preset, kind):
        """dirs/<package>/<preset>/<kind>: kind package (the package's own composition), tip (a measurement's side A:
        the package's tip alone or with its benchmark sources, and the programs kept there), old (the old code), aside
        (a compile time's two sides) or probe (a reviewer's, removed after its request); DESIGN 1373."""
        return os.path.join(self.dirs_root, package_id_part(branch), preset, kind)

    def all_directories(self, with_state=True):
        out = []
        if not os.path.isdir(self.dirs_root):
            return out
        for pkg in sorted(os.listdir(self.dirs_root)):
            p = os.path.join(self.dirs_root, pkg)
            if not os.path.isdir(p):
                continue
            for preset in sorted(os.listdir(p)):
                q = os.path.join(p, preset)
                if not os.path.isdir(q):
                    continue
                for kind in sorted(os.listdir(q)):
                    home = os.path.join(q, kind)
                    if kind.startswith('.'):   # a removal begun (REMOVING), never a directory
                        continue
                    if os.path.isdir(home) and (not with_state or os.path.exists(os.path.join(home, 'state.json'))):
                        out.append(home)
        return out

    def remove_directory(self, home):
        """The runner's one way to remove what it later trusts by its existence: a package's directory of any kind,
        a kept program or a kept tree, the base (DESIGN 1373, round 1). The removal starts with one atomic step, a
        rename to REMOVING + its name beside it, so that a runner killed while removing never leaves a half
        directory under its own name, where the next request would take it for whole; then it is removed whole (its
        read-only directories too, never through a link: remove_tree), and its parents left empty up to dirs/. A
        start finishes a removal a dead runner left under that name (finish_removals). A path whose parent does not
        resolve to --builds or a directory under it (a link among its parents leading out) is refused and stays.
        What cannot be removed stays, under the marked name, and a start tries again."""
        root = os.path.realpath(self.builds)
        parent = os.path.realpath(os.path.dirname(os.path.abspath(home)))
        if parent != root and not parent.startswith(root + os.sep):
            print('build_seat: %s not removed: it does not lie under %s' % (home, self.builds), file=sys.stderr)
            return False
        if not os.path.lexists(home):
            return True
        marked = os.path.join(os.path.dirname(home), REMOVING + os.path.basename(home))
        try:
            if os.path.lexists(marked):   # an earlier removal of the same name that could not finish
                remove_tree(marked)
            os.rename(home, marked)
            remove_tree(marked)
        except OSError as e:
            print('build_seat: %s not removed whole: %s' % (home, e), file=sys.stderr)
            return False
        self.drop_empty_parents(os.path.dirname(home))
        return True

    def drop_empty_parents(self, d):
        while d.startswith(self.dirs_root + os.sep) and os.path.isdir(d) and not os.listdir(d):
            os.rmdir(d)
            d = os.path.dirname(d)

    def finish_removals(self):
        """A start: every removal a dead runner left half done finished. remove_directory renames what it removes to
        REMOVING + its name before the first file goes, so such a name is a removal begun, never a directory to keep:
        under --builds (the base), dirs/<package>/<preset>/ (a directory of any kind) and a tip directory's kept/ (a
        kept program or tree). Each is named with its size."""
        places = [self.builds]
        if os.path.isdir(self.dirs_root):
            for pkg in sorted(os.listdir(self.dirs_root)):
                p = os.path.join(self.dirs_root, pkg)
                if os.path.isdir(p) and not os.path.islink(p):
                    places += [os.path.join(p, q) for q in sorted(os.listdir(p))
                               if os.path.isdir(os.path.join(p, q)) and not os.path.islink(os.path.join(p, q))]
        places += [os.path.join(h, 'kept') for h in self.all_directories(with_state=False)
                   if os.path.isdir(os.path.join(h, 'kept')) and not os.path.islink(os.path.join(h, 'kept'))]
        for place in places:
            for name in sorted(os.listdir(place)) if os.path.isdir(place) else []:
                if not name.startswith(REMOVING):
                    continue
                path = os.path.join(place, name)
                kb = du_kb(path)
                try:
                    remove_tree(path)
                except OSError as e:
                    print('build_seat: %s not removed whole: %s' % (path, e), file=sys.stderr)
                    continue
                print('build_seat: %s removed (%d KB): its removal was left half done by a runner that died in it; '
                      'finished' % (path, kb), file=sys.stderr)
                self.drop_empty_parents(place)

    def save_state(self, home=None, **fields):
        home = home or self.home
        if home is None:
            return
        st = read_state(home)
        st.update(fields)
        write_whole(os.path.join(home, 'state.json'), st)

    def probe_copy(self):
        """Once at the start: whether the volume of --builds clones (copy_tree's clone: APFS clonefile, a reflink on
        Linux; on Windows the system's CopyFile2, which block-clones on a Dev Drive by itself): a small file cloned.
        A volume that does not clone gets full copies; the log says which."""
        d = tempfile.mkdtemp(prefix='.copy-probe-', dir=self.builds)
        try:
            src = os.path.join(d, 'a')
            with open(src, 'w') as f:
                f.write('build seat copy probe\n')
            ok = copy_tree(src, os.path.join(d, 'b'), 'clone', probe=True)
        finally:
            shutil.rmtree(d, ignore_errors=True)
        self.copy_mode = 'clone' if ok else 'copy'
        print('build_seat: the volume of %s %s: directories are made by %s' % (
            self.builds, 'clones' if ok else 'does not clone', 'copy-on-write clones' if ok else
            'full copies (each directory its whole size)'), file=sys.stderr)

    def make_directory(self, src, dst, fields):
        """dst made from the directory src (the base, or a package's directory for its aside and probe), by the
        volume's clone or a full copy: its tree with its git directory, and its configuration's build directory
        alone; its record that of src, the fields given in place of src's (the tip of a directory made from the base
        for a package is the package's: the first lay moves its tree there). The free space is checked first;
        state.json is written last, so that a start removes a directory a dead runner left half made."""
        free = shutil.disk_usage(self.builds).free
        if free < self.min_free_gb * 2 ** 30:
            raise Refused('the volume of %s has %.1f GB free, below the runner\'s bound of %d GB (--min-free-gb): no '
                          'directory is made. The coordinator drops finished packages (tools/build_request.py '
                          '--branch B --drop) or frees the volume' % (self.builds, free / 2 ** 30, self.min_free_gb))
        if os.path.lexists(dst):
            self.remove_directory(dst)
        preset = fields['preset']
        start = time.monotonic()
        os.makedirs(os.path.join(dst, 'build'))
        for part in ('tree', os.path.join('build', preset)):
            if os.path.isdir(os.path.join(src, part)):
                if not copy_tree(os.path.join(src, part), os.path.join(dst, part), self.copy_mode):
                    raise Refused('the copy of %s to %s failed' % (os.path.join(src, part), dst))
        seconds = round(time.monotonic() - start, 2)
        st = read_state(src)
        record = {'dir': dst, 'tip': st.get('tip'), 'tip_tree': st.get('tip_tree'), 'laid': st.get('laid'),
                  'made': time.time(), 'made_from': src, 'made_from_tip': st.get('tip'), 'made_seconds': seconds,
                  'copy_mode': self.copy_mode, 'refreshed': False, 'requests': 0}
        record.update(fields)
        if os.environ.get('SGCL_BUILD_SEAT_TEST_DIE_IN_MAKE') == fields.get('kind'):
            os._exit(9)   # the test of a runner killed while it makes a directory: its copy whole, no state.json
        write_whole(os.path.join(dst, 'state.json'), record)
        return seconds

    # --- the build path ----------------------------------------------------------------------------------------

    def enter(self, home, rid):
        """home renamed to the build path, its owner written down first (bp.owner: the directory's name and the
        request): a start that finds the build path held gives it back by that name (recover_build_path)."""
        if os.path.lexists(self.bp) or os.path.exists(self.owner_path):
            self.recover_build_path()
        write_whole(self.owner_path, {'home': home, 'request': rid, 'groups': [], 'entered': time.time()})
        os.rename(home, self.bp)
        if os.environ.get('SGCL_BUILD_SEAT_TEST_DIE_AFTER_ENTER') == '1':
            os._exit(9)   # the test of a runner killed between the rename and anything after it
        self.home, self.tree, self.entered, self.groups = self.bp, os.path.join(self.bp, 'tree'), home, []
        GROUP_HOOK[:] = [self.on_group]
        self.save_state(entered=time.time())

    def leave(self):
        """Every process group of the request's runs ended and waited for, then the directory given its name back:
        a run that went on inside it would write into the directory while reading the next one's files through the
        build path (DESIGN 1343, fix 3)."""
        if self.entered is None:
            return
        GROUP_HOOK[:] = []
        self.end_groups([(g, s) for g, s in self.groups])
        os.rename(self.bp, self.entered)
        os.remove(self.owner_path)
        self.home = self.tree = self.entered = None
        self.groups = []

    def on_group(self, pgid):
        """run_capped started a run in the process group pgid: recorded with the build path's owner."""
        self.groups.append((pgid, process_start(pgid)))
        owner = read_state(self.owner_path, whole=True)
        owner['groups'] = [list(g) for g in self.groups]
        write_whole(self.owner_path, owner)

    def end_groups(self, groups):
        """Each recorded process group ended (SIGKILL) and waited for until none of its processes is left, at most a
        minute; a group whose leader's id another process took since (another start time) is not touched."""
        for pgid, started in groups:
            if not group_is_ours(pgid, started):
                continue
            kill_group(pgid, signal.SIGKILL)
            deadline = time.monotonic() + 60
            while group_alive(pgid) and time.monotonic() < deadline:
                time.sleep(0.05)
            if group_alive(pgid):
                print('build_seat: the process group %d did not end within a minute' % pgid, file=sys.stderr)

    def recover_build_path(self):
        """The build path as a dead runner (or a failed rename) left it: the recorded process groups ended and
        waited for; a lay left half done finished (git read-tree --reset -u to the tree it was laying); a git lock
        left by a killed git removed; the directory renamed back by the name its owner file and its state.json both
        give. Names that disagree, or a directory of that name present beside it, stop the runner with a line: the
        coordinator decides, nothing is guessed."""
        owner = read_state(self.owner_path, whole=True) if os.path.exists(self.owner_path) else {}
        self.end_groups([tuple(g) for g in owner.get('groups', [])])
        if not os.path.lexists(self.bp):
            if os.path.exists(self.owner_path):
                os.remove(self.owner_path)   # the rename back was done; its owner file was not removed
            return
        st = read_state(self.bp)
        home = owner.get('home')
        problem = None
        if not home:
            problem = 'no owner file names it (%s)' % self.owner_path
        elif st.get('dir') != home:
            problem = 'its owner file names %s, its state.json %s' % (home, st.get('dir'))
        elif os.path.lexists(home):
            problem = 'a directory %s is present beside it' % home
        if problem:
            print('build_seat: the build path %s is held and %s: the runner stops; the coordinator renames it back '
                  'or removes it' % (self.bp, problem), file=sys.stderr)
            sys.exit(4)
        tree = os.path.join(self.bp, 'tree')
        gitdir = os.path.join(tree, '.git')
        for lock in ('index.lock', 'HEAD.lock'):
            if os.path.exists(os.path.join(gitdir, lock)):
                os.remove(os.path.join(gitdir, lock))
                print('build_seat: %s: a stale %s removed' % (home, lock), file=sys.stderr)
        if st.get('laying'):
            git(tree, 'read-tree', '--reset', '-u', st['laying'], check=False)
            st['laid'], st['laying'] = st['laying'], None
            write_whole(os.path.join(self.bp, 'state.json'), st)
            print('build_seat: %s: a lay left half done finished (read-tree --reset -u)' % home, file=sys.stderr)
        os.rename(self.bp, home)
        os.remove(self.owner_path)
        print('build_seat: the build path given back to %s (request %s)' % (home, owner.get('request')),
              file=sys.stderr)

    # --- the base ----------------------------------------------------------------------------------------------

    def init_store(self):
        """builds/git: the seat's own object store (a bare repository whose alternates name the repository's
        objects), where the compositions' trees and the requests' blobs are written: never into the repository,
        whose gc would not know them (DESIGN 1343)."""
        if os.path.isdir(os.path.join(self.store, 'objects')):
            return
        git(self.builds, 'init', '--bare', '--quiet', '--template=', self.store)
        git(self.store, 'config', 'gc.auto', '0')
        with open(os.path.join(self.store, 'objects', 'info', 'alternates'), 'w') as f:
            f.write(repo_objects(self.repo) + '\n')

    def new_tree(self, tree, tip):
        """A directory's tree made from nothing: a git directory of its own (not a worktree of the repository) whose
        objects are the store's and the repository's, the tip's files written, its submodules filled."""
        os.makedirs(tree)
        git(tree, 'init', '--quiet', '--template=')
        git(tree, 'config', 'gc.auto', '0')
        with open(os.path.join(tree, '.git', 'objects', 'info', 'alternates'), 'w') as f:
            f.write(os.path.join(self.store, 'objects') + '\n' + repo_objects(self.repo) + '\n')
        git(tree, 'read-tree', tip)
        git(tree, 'checkout-index', '-a', '-f')
        git(tree, 'update-ref', '--no-deref', 'HEAD', tip)

    def make_base(self, tip, tip_tree):
        """The base made from nothing in base.making/ (its tree at the tip, no configuration built) and renamed to
        base/ whole: a making that fails, here or by a dead runner (recover), leaves no base and no base.making."""
        making = self.base + '.making'
        if os.path.lexists(making):
            remove_tree(making)
        self.init_store()
        try:
            os.makedirs(making)
            self.new_tree(os.path.join(making, 'tree'), tip)
            os.makedirs(os.path.join(making, 'build'))
            write_whole(os.path.join(making, 'state.json'), {
                'dir': self.base, 'kind': 'base', 'tip': tip, 'tip_tree': tip_tree, 'laid': tip_tree, 'presets': {},
                'made': time.time(), 'refreshed': True})
            os.rename(making, self.base)
        except Exception:
            if os.path.lexists(making):
                remove_tree(making)
            raise

    @staticmethod
    def built_at(pst):
        """The tip a configuration of the base was last built at whole, or None: a record of a follow that failed,
        was stopped or was given up is no build (the form of round 0 wrote ok false with built; DESIGN 1327)."""
        return pst.get('built') if pst.get('ok') is True else None

    def follow(self, preset, targets, rid, jobs=None, interrupt=None):
        """The base brought to the tip and its build of preset to the targets it keeps, built in place under the
        build path (DESIGN 1339, 1343): the library (BASE_TARGETS) and the request's targets, never all, each only
        where the tip's build graph has it (read with ninja after the configure): a target only a package's files add
        is no target of the base (round 1, D2). What was built at a tip spares a second follow of the same targets
        at that tip and nothing else: no request's targets are built for another's (DESIGN 1525 point 1).
        Kept per configuration: the base's tree follows the tip once, each configuration's build directory is built
        at that tip when it is next followed. A configuration is recorded built at the tip only by a follow whose
        build ended ok, not stopped and not given up for a request; any other is recorded as its last follow and
        tried again, its build kept going past a failure (-k 0) so that the base holds what does build (round 1,
        D1, D4). Returns the step, or None when nothing was owed."""
        tip = self.tip()
        tip_tree = self.tree_of_commit(tip)
        made = not os.path.isdir(self.base)
        if made:
            self.make_base(tip, tip_tree)
        st = read_state(self.base)
        pst = st.get('presets', {}).get(preset, {})
        built = self.built_at(pst)
        # what the base holds built at this tip: read only to skip a follow that would build nothing, never built
        # again for another request (DESIGN 1525 point 1: nothing one request named shapes another's work)
        known = set(pst.get('targets', [])) if built == tip else set()
        settled = known | set(pst.get('absent', [])) if built == tip else set()
        targets = [t for t in targets if t != ALL_TARGET]
        if st.get('tip') == tip and built == tip and set(targets) <= settled:
            return None
        asked = sorted(set(BASE_TARGETS) | set(targets))
        name = 'follow the base: %s at %s' % (preset, tip[:12])
        req = {'preset': preset, 'jobs': jobs or self.max_jobs or os.cpu_count() or 8}
        start = time.monotonic()
        self.enter(self.base, rid)
        try:
            moved = st.get('tip') != tip
            self.lay(tip_tree, tip)   # a made base's submodules are filled here
            if moved:
                self.save_state(tip=tip, tip_tree=tip_tree)
            self.cur_plugin = self.plugin(tip)
            bdir = os.path.join(self.home, 'build', preset)
            step = self.build(req, bdir, [], name, configure_only=True)
            want, absent = [], []
            if step['ok']:
                outputs = ninja_outputs(bdir)
                if outputs is None:
                    step.update(ok=False, exit=1, failing=['%s holds no build graph ninja reads: the base builds a '
                                                           'configuration of the Ninja generator alone' % bdir])
                else:
                    want = [t for t in asked if t in outputs]
                    absent = [t for t in asked if t not in outputs]
                    if want:
                        how = step['configure']   # what the configure above did, not "earlier in this request"
                        step = dict(self.build(req, bdir, want, name, interrupt=interrupt, keep_going=True),
                                    configure=how)
            stopped, interrupted = bool(STOP), bool(step.get('interrupted'))
            step.update(kind='follow', base_made=made, tip=tip, tip_moved=moved, from_tip=st.get('tip'),
                        asked=asked, absent=absent, stopped=stopped)
            presets = read_state(self.home).get('presets', {})
            if step['ok'] and not stopped and not interrupted:
                presets[preset] = {'built': tip, 'ok': True, 'targets': sorted(known | set(want)),
                                   'absent': sorted(set(absent) | set(pst.get('absent', []) if built == tip else [])),
                                   'at': time.time(),
                                   'units': step.get('units'), 'seconds': step.get('seconds')}
            else:
                presets[preset] = dict(presets.get(preset, {}), last_follow={
                    'tip': tip, 'at': time.time(), 'units': step.get('units'), 'targets': want,
                    'why': 'stopped' if stopped else 'given up for a request' if interrupted else 'failed',
                    'failing': (step.get('failing') or [])[:5]})
            self.save_state(presets=presets)
        finally:
            self.leave()
        step['wall'] = round(time.monotonic() - start, 2)
        return step

    def follow_idle(self):
        """The queue is empty and the tip moved, or a configuration of the base was not built at its tip: each
        configuration followed, given up at once when a request arrives (its build stopped; the next empty queue goes
        on from what was built). A configuration whose follow failed at this tip is not tried again here until the
        tip moves (an empty queue would build the same failure over and over); the next request that makes a
        directory of it tries again."""
        if not os.path.isdir(self.base) or os.path.lexists(self.bp):
            return
        try:
            tip = self.tip()
        except Refused:
            return
        st = read_state(self.base)
        owed = []
        for p, s in sorted(st.get('presets', {}).items()):
            last = s.get('last_follow') or {}
            if st.get('tip') == tip and self.built_at(s) == tip:
                continue
            if last.get('why') == 'failed' and last.get('tip') == tip:
                continue
            owed.append(p)
        if not owed:
            return
        rid = 'follow-%d' % time.time_ns()
        self.logdir = os.path.join(self.dirs['logs'], rid)
        os.makedirs(self.logdir, exist_ok=True)
        self.step_no = 0
        self.configured = {}
        record = {'id': rid, 'tip': tip, 'started': time.time(), 'steps': []}
        for preset in owed:
            if self.waiting() or STOP:
                record['given_up'] = 'a request arrived'
                break
            try:
                step = self.follow(preset, [], rid, interrupt=lambda: bool(self.waiting()))
            except (Refused, OSError) as e:
                record['steps'].append({'name': 'follow %s' % preset, 'ok': False, 'failing': [str(e)[:500]]})
                break
            if step:
                record['steps'].append(step)
                if step.get('interrupted'):
                    record['given_up'] = 'a request arrived'
                    break
        record['finished'] = time.time()
        write_whole(os.path.join(self.logdir, 'follow.json'), record)
        self.write_held()

    # --- the hand-over -----------------------------------------------------------------------------------------

    def ho(self, result):
        ho = result.setdefault('handover', {'dir': os.path.join(self.dirs['handover'], result['id']),
                                            'programs': {}, 'compositions': {}})
        os.makedirs(ho['dir'], exist_ok=True)
        return ho

    def hand_file(self, result, src, name):
        """One file handed over as it is (a fuzz harness, a probe): a clone in the request's directory."""
        ho = self.ho(result)
        dst = os.path.join(ho['dir'], name)
        clone_copy(src, dst)
        ho['programs'][name] = {'built': src, 'path': dst}
        return dst

    def tree_entries(self):
        """The entries of the directory's tree a hand-over copies: all but .git and what git ignores (the build
        directories a run makes there: build-fuzz/, build-docs-sim/)."""
        names = sorted(e for e in os.listdir(self.tree) if e != '.git')
        if not names:
            return []
        query = ''.join((e + '/' if os.path.isdir(os.path.join(self.tree, e)) else e) + '\0' for e in names)
        r = subprocess.run(['git', '-C', self.tree, 'check-ignore', '-z', '--stdin'], input=query,
                           capture_output=True, text=True, env=git_env())
        ignored = {p.rstrip('/') for p in r.stdout.split('\0') if p}
        return [e for e in names if e not in ignored]

    def hand(self, result, bdir, program, name, where='package'):
        """Hands over a program of the build directory whole: the program, the helpers its build files list
        (<bdir>/tests/helpers/<program>.txt: the programs, plugins and directories it starts or loads by their
        place in the build directory), the libraries of the build directory any of them links, and a copy of
        the directory's tree as it stands (the composition they were built from), all clones in the request's
        directory. A program or helper naming a path of the build directory that is none of these is refused, and
        so is the whole hand-over: never half of one. The debug information of every copy whose debug map names
        objects is packed beside it (pack_debug_info): what it reads of the build path would be another
        directory's once the request ends. The answer gives the environment (SGCL_TEST_SOURCE_DIR,
        SGCL_TEST_HELPER_DIR) and the command that runs it so; a program of the seat's build refuses to run without
        them anywhere but where it was built (tests/seat_guard.h)."""
        src = self.find_program(bdir, program)
        ho = self.ho(result)
        pre = '' if where == 'package' else where + '-'
        comp = ho['compositions'].get(where)
        if comp is None:
            comp = {'tree': os.path.join(ho['dir'], pre + 'tree'), 'helpers': os.path.join(ho['dir'], pre + 'helpers'),
                    'from': self.laid, 'tip': self.cur_tip, 'directory': self.entered}
            os.makedirs(comp['tree'])
            os.makedirs(comp['helpers'])
            for entry in self.tree_entries():
                clone_copy(os.path.join(self.tree, entry), os.path.join(comp['tree'], entry))
            ho['compositions'][where] = comp
        listed = []
        manifest = os.path.join(bdir, 'tests', 'helpers', program + '.txt')
        if os.path.exists(manifest):
            with open(manifest) as f:
                listed = [l.strip() for l in f if l.strip()]
        # the build directory alone: the tree's sources, which a program names (its source root, __FILE__), lie
        # beside it under the build path and are handed over as tree/
        prefixes = sorted({bdir, os.path.realpath(bdir)})
        stale = not_current(bdir, listed)
        if stale:
            raise Refused('%s: its helper(s) %s, listed by the build files, are not up to date in this composition '
                          '(a dry run of ninja): not handed over' % (program, ', '.join(stale)))
        hdir = comp['helpers']
        dst = os.path.join(ho['dir'], name)
        clone_copy(src, dst)
        todo = [(src, dst)]
        mine = set()   # the entries of the helpers' directory this program uses: a kept program takes them along
        for h in listed:
            if not os.path.exists(h):
                raise Refused('%s: its helper %s, listed by the build files, was not built: not handed over'
                              % (program, h))
            hd = os.path.join(hdir, os.path.basename(h))
            mine.add(os.path.basename(h))
            if not os.path.exists(hd):
                clone_copy(h, hd)
            if os.path.isfile(h):
                todo.append((h, hd))
        allowed = set(listed)
        listed_dirs = [h.rstrip('/') + '/' for h in listed if os.path.isdir(h)]
        done = set()
        packed = []
        start = time.monotonic()
        while todo:
            orig, copy = todo.pop(0)
            if copy in done or not is_object_file(copy):
                continue
            done.add(copy)
            got = pack_debug_info(orig, copy, prefixes)
            if got:
                packed.append(got)
            rpaths, libs = load_commands(orig)
            build_rpaths = [r for r in rpaths if under(expand_loader(r, orig), prefixes)]
            build_libs = []
            for lib in libs:
                where_lib = resolve_library(lib, orig, rpaths)
                if where_lib and under(where_lib, prefixes):
                    build_libs.append((lib, where_lib))
            known = allowed | set(rpaths) | {l for l, _ in build_libs} | {w for _, w in build_libs}
            for e in embedded_paths(orig, prefixes):
                if e in known or any(e.startswith(d) for d in listed_dirs) or \
                        e.rstrip('/') in [x.rstrip('/') for x in prefixes]:
                    continue
                raise Refused('%s names %s in the build directory, which %s does not list (sgcl_test_helpers in '
                              'the build files): not handed over' % (os.path.basename(copy), e,
                                                                      os.path.relpath(manifest, bdir)))
            for lib, where_lib in build_libs:
                hd = os.path.join(hdir, os.path.basename(where_lib))
                mine.add(os.path.basename(where_lib))
                if not os.path.exists(hd):
                    clone_copy(where_lib, hd)
                todo.append((where_lib, hd))
            if build_rpaths or any(not l.startswith('@') for l, _ in build_libs):
                relink(copy, hdir, build_rpaths, [(l, w) for l, w in build_libs if not l.startswith('@')])
        ho['programs'][name] = handed_program(comp, src, dst, packed, round(time.monotonic() - start, 2), mine)
        return dst

    # --- side A and the programs the tip directory keeps (DESIGN 1373) -----------------------------------------

    def side_a(self, rid, req, result, own, files, tip, tip_tree):
        """The measurements' side A: the package's tip alone, or with the benchmark sources the runs name (files of
        the set under benchmarks/, --measure-file), in the package's tip directory, made from the base and laid with
        nothing else. A program built there is kept in the directory by (its tip, the configuration, the program and
        those files' blobs: kept_key) and handed to every later measurement of the same key as it is, cloned into
        the request's hand-over, without a build step. Returns False when side A did not build."""
        branch, preset = req['branch'], req['preset']
        measures = [r for r in req['runs'] if r['kind'] == 'measure']
        bench = {p: files[p] for p in measures[0].get('files', [])}
        side_tree = self.tree_of(tip, bench) if bench else tip_tree
        programs = []
        for r in measures:
            if r['program'] not in programs:
                programs.append(r['program'])
        home = self.side_directory(own, branch, preset, 'tip', result)
        result['composition']['tip_side'] = home
        keys = {p: kept_key(tip, preset, p, bench) for p in programs}
        found = {p: self.kept_program(home, keys[p]) for p in programs}
        missing = [p for p in programs if not found[p]]
        start = time.monotonic()
        if missing:
            self.enter(home, rid)
            try:
                bdir = os.path.join(self.home, 'build', preset)
                self.lay(side_tree, tip)
                self.save_state(side_files=sorted(bench))
                step = self.build(req, bdir, missing, SIDE_A)
                if not step['ok']:
                    step.update(kept=[], built=[], directory=home, files=sorted(bench))
                    result['steps'].append(step)
                    result['reason'] = 'side A (the tip alone%s) did not build' % (
                        ', with the benchmark files %s' % ', '.join(sorted(bench)) if bench else '')
                    return False
                for p in missing:
                    self.hand(result, bdir, p, 'A_' + p, 'A')
                    self.keep(result, p, 'A_' + p, keys[p], bench, side_tree, rid)
                self.finish(req, rid, tip, req['base'], side_tree)
            finally:
                self.leave()
        else:
            now = load()
            step = {'name': SIDE_A, 'kind': 'build', 'targets': [], 'log': None, 'load_start': now, 'load_end': now,
                    'tree': None, 'build_dir': None, 'composition': side_tree, 'timed_out': False, 'ok': True,
                    'exit': 0, 'units': 0, 'compile_user': 0.0, 'compile_sys': 0.0, 'links': 0, 'link_user': 0.0,
                    'link_sys': 0.0, 'total_user': None, 'total_sys': None, 'units_by_dir': {}, 'failing': [],
                    'configure': 'none: every program of side A was kept'}
        for p in programs:
            if found[p]:
                self.hand_kept(result, home, found[p], 'A_' + p)
        step.update(kept=[p for p in programs if found[p]], built=missing, directory=home, files=sorted(bench))
        if not missing:
            step['seconds'] = round(time.monotonic() - start, 2)
        result['steps'].append(step)
        return True

    def kept_program(self, home, key):
        """The program side A keeps in the tip directory home under key, with the tree it was built from, or None."""
        d = os.path.join(home, 'kept', key)
        meta = read_state(os.path.join(d, 'kept.json'), whole=True)
        tree = os.path.join(home, 'kept', 'tree-%s' % meta.get('tree'))
        if meta.get('key') != key or not os.path.isdir(tree) or not os.path.exists(os.path.join(d, meta['name'])):
            return None
        return dict(meta, dir=d, tree_dir=tree)

    def keep(self, result, program, name, key, bench, side_tree, rid):
        """A program of side A just handed over kept in the tip directory under the build path: kept/<key>/ (the
        copy, its packed debug information and its helpers as the hand-over holds them, kept.json written last) and
        kept/tree-<tree>/ (the tree it was built from, shared by the programs of that tree), each made under a
        .making- name and renamed whole, a start removing one a dead runner left. One program is kept for each
        program: the one kept for other benchmark files is dropped, and a tree no kept program names."""
        ho = result['handover']
        prog = ho['programs'][name]
        comp = ho['compositions']['A']
        root = os.path.join(self.home, 'kept')
        os.makedirs(root, exist_ok=True)
        tree = os.path.join(root, 'tree-' + side_tree)
        if not os.path.isdir(tree):
            making = os.path.join(root, '.making-tree-' + side_tree)
            if os.path.lexists(making):
                self.remove_directory(making)
            clone_copy(comp['tree'], making)
            os.rename(making, tree)
        making = os.path.join(root, '.making-' + key)
        if os.path.lexists(making):
            self.remove_directory(making)
        os.makedirs(os.path.join(making, 'helpers'))
        for suffix in ('', '.dSYM'):
            if os.path.lexists(prog['path'] + suffix):
                clone_copy(prog['path'] + suffix, os.path.join(making, name + suffix))
        for h in prog['helper_files']:
            for x in (h, h + '.dSYM'):
                if os.path.lexists(os.path.join(comp['helpers'], x)):
                    clone_copy(os.path.join(comp['helpers'], x), os.path.join(making, 'helpers', x))
        if os.environ.get('SGCL_BUILD_SEAT_TEST_DIE_IN_KEEP') == '1':
            os._exit(9)   # the test of a runner killed while it keeps a program: a .making- entry left
        packed = [dict(p, dsym=os.path.relpath(p['dsym'], ho['dir'])) for p in prog['debug_info']['packed']]
        write_whole(os.path.join(making, 'kept.json'), {
            'key': key, 'program': program, 'name': name, 'tip': self.cur_tip, 'preset': result.get('preset'),
            'files': [file_entry(p, entry_state(e)) for p, e in sorted(bench.items())], 'tree': side_tree,
            'made': time.time(), 'request': rid, 'packed': packed, 'helpers': prog['helper_files']})
        for entry in sorted(os.listdir(root)):
            if entry.startswith(('.', 'tree-')):
                continue
            meta = read_state(os.path.join(root, entry, 'kept.json'), whole=True)
            if entry == key or meta.get('program') in (None, program):
                self.remove_directory(os.path.join(root, entry))
        os.rename(making, os.path.join(root, key))
        kept = []
        for entry in sorted(os.listdir(root)):
            meta = read_state(os.path.join(root, entry, 'kept.json'), whole=True) if not entry.startswith(
                ('.', 'tree-')) else {}
            if meta:
                kept.append({'program': meta['program'], 'files': [f['path'] for f in meta.get('files', [])],
                             'tree': meta['tree'], 'request': meta['request'], 'made': meta['made']})
        trees = {k['tree'] for k in kept}
        for entry in sorted(os.listdir(root)):
            if entry.startswith('tree-') and entry[5:] not in trees:
                self.remove_directory(os.path.join(root, entry))
        self.save_state(kept=kept)

    def hand_kept(self, result, home, kept, name):
        """A program the tip directory keeps handed over as side A: its copy, its debug information and its helpers
        cloned into the request's hand-over, beside the tree it was built from (A-tree/, A-helpers/), its command
        made for this hand-over as hand() makes one. Nothing is built."""
        ho = self.ho(result)
        comp = ho['compositions'].get('A')
        if comp is None:
            comp = {'tree': os.path.join(ho['dir'], 'A-tree'), 'helpers': os.path.join(ho['dir'], 'A-helpers'),
                    'from': kept['tree'], 'tip': kept['tip'], 'directory': home}
            clone_copy(kept['tree_dir'], comp['tree'])
            os.makedirs(comp['helpers'])
            ho['compositions']['A'] = comp
        dst = os.path.join(ho['dir'], name)
        for suffix in ('', '.dSYM'):
            if os.path.lexists(os.path.join(kept['dir'], name + suffix)):
                clone_copy(os.path.join(kept['dir'], name + suffix), dst + suffix)
        helpers = os.path.join(kept['dir'], 'helpers')
        for x in sorted(os.listdir(helpers)):
            if not os.path.lexists(os.path.join(comp['helpers'], x)):
                clone_copy(os.path.join(helpers, x), os.path.join(comp['helpers'], x))
        packed = [dict(p, dsym=os.path.join(ho['dir'], p['dsym'])) for p in kept.get('packed', [])]
        ho['programs'][name] = dict(handed_program(comp, os.path.join(kept['dir'], name), dst, packed, 0.0,
                                                   kept.get('helpers', [])),
                                    kept={'request': kept['request'], 'made': kept['made'], 'dir': kept['dir']})

    def drop_handover(self, result):
        ho = result.pop('handover', None)
        if ho:
            shutil.rmtree(ho['dir'], ignore_errors=True)

    def close_handover(self, result, req):
        ho = result.get('handover')
        if not ho:
            return
        write_whole(os.path.join(ho['dir'], 'handover.json'), {
            'id': result['id'], 'branch': req.get('branch'), 'review_probe': bool(req.get('review_probe')),
            'created': time.time(), 'composition': result.get('composition'), 'programs': ho['programs'],
            'compositions': ho['compositions']})

    # --- the composition and the lay ---------------------------------------------------------------------------

    def tip(self):
        return git(self.repo, 'rev-parse', '--verify', self.tip_ref + '^{commit}').strip()

    def tree_of_commit(self, rev):
        return git(self.repo, 'rev-parse', '--verify', rev + '^{tree}').strip()

    def import_blobs(self, rid, entries):
        """The request's blobs in the seat's store (builds/git, whose alternates name the repository's objects):
        those neither holds read from the request's payload (<queue>/payload/<id>/objects, a git object directory
        the client wrote) and written into the store with `git hash-object -w`, each required to come out under the
        id the request names. Nothing is written into the repository (DESIGN 1343)."""
        self.init_store()
        want = sorted({e['blob'] for e in entries if not e.get('removed')})
        if not want:
            return 0
        r = subprocess.run(['git', '-C', self.store, 'cat-file', '--batch-check'],
                           input=''.join(w + '\n' for w in want),
                           capture_output=True, text=True, env=git_env())
        missing = [line.split()[0] for line in r.stdout.splitlines() if line.endswith(' missing')]
        if not missing:
            return 0
        objects = os.path.join(self.dirs['payload'], rid, 'objects')
        if not os.path.isdir(objects):
            raise Refused('the blob(s) %s are in neither the repository nor the request\'s payload' % ', '.join(
                m[:12] for m in missing[:10]))
        env = dict(os.environ, GIT_OBJECT_DIRECTORY=objects)
        env.pop('GIT_ALTERNATE_OBJECT_DIRECTORIES', None)
        r = subprocess.run(['git', '-C', self.repo, 'cat-file', '--batch'],
                           input=''.join(m + '\n' for m in missing).encode(),
                           capture_output=True, env=git_env(env))
        out, at, paths = r.stdout, 0, []
        unpack = os.path.join(self.logdir, 'blobs')
        os.makedirs(unpack, exist_ok=True)
        for m in missing:
            nl = out.index(b'\n', at)
            head = out[at:nl].decode(errors='replace').split()
            if len(head) != 3 or head[1] != 'blob':
                raise Refused('the request\'s payload lacks the blob %s (%s)' % (m, ' '.join(head[1:]) or 'nothing'))
            size = int(head[2])
            path = os.path.join(unpack, m)
            with open(path, 'wb') as f:
                f.write(out[nl + 1:nl + 1 + size])
            at = nl + 1 + size + 1
            paths.append(path)
        r = subprocess.run(['git', '-C', self.store, 'hash-object', '-w', '--no-filters', '--stdin-paths'],
                           input=''.join(p + '\n' for p in paths), capture_output=True, text=True,
                           env=git_env())
        made = r.stdout.split()
        shutil.rmtree(unpack, ignore_errors=True)
        if r.returncode != 0 or made != missing:
            bad = [m for m, got in zip(missing, made) if m != got]
            raise Refused('the request\'s payload does not hold the blobs it names (%s)' % (
                ', '.join(b[:12] for b in bad[:10]) or r.stderr.strip()[:300]))
        return len(missing)

    def merge_three(self, base, tip, path, mine, theirs):
        """The three-way merge of one file of MERGED_FILES (DESIGN 1525 point 7): the blob of base, of the tip
        (`theirs`, (mode, blob)) and of the request (`mine`, a file entry) merged by `git merge-file` in the seat's
        store, with the histogram diff `git merge-tree` uses, so that the composition holds what --verify's merge
        makes of it. Returns (the merged entry, None), or (None, why) for a conflict as git counts one: changed
        lines of both sides that meet, a removal on one side against a change on the other, modes that differ from
        the base's on both sides and from each other (a mode changed on one side is taken, as git takes it)."""
        if mine.get('removed') or theirs is None:
            return None, 'removed on one side and changed on the other, a conflict as git counts it'
        listed = git(self.repo, 'ls-tree', base, '--', path, check=False).split()
        old_mode = listed[0] if listed else None
        if mine['mode'] == theirs[0] or theirs[0] == old_mode:
            mode = mine['mode']
        elif mine['mode'] == old_mode:
            mode = theirs[0]
        else:
            return None, 'its mode changed on both sides to different modes, a conflict as git counts it'
        self.init_store()
        old = git(self.repo, 'rev-parse', '--verify', '-q', '%s:%s' % (base, path), check=False).strip()
        if not old:
            old = git(self.store, 'hash-object', '-w', '--stdin', data='').strip()   # added on both sides
        r = subprocess.run(['git', '-C', self.store, 'merge-file', '--object-id', '-q', '--diff-algorithm=histogram',
                            theirs[1], old, mine['blob']], capture_output=True, text=True, env=git_env())
        if r.returncode != 0:
            return None, ('%d conflicting hunk(s)' % r.returncode) if 0 < r.returncode < 128 else \
                'git merge-file failed: %s' % r.stderr.strip()[:200]
        blob = r.stdout.strip()
        if not OBJECT_ID.fullmatch(blob):
            return None, 'git merge-file gave no blob'
        return {'path': path, 'mode': mode, 'blob': blob}, None

    def refuse_both_sides(self, base, tip, files, whose):
        """A file the files carry that the directory's tip changed since base, with content other than the tip's,
        is refused by name: laid over the tip, it would take the tip's change out without a word. A file of
        MERGED_FILES (the decisions log, which no build reads) is merged with the tip's instead (merge_three) and
        refused only on a conflict (DESIGN 1524 point 6, 1525 point 7). Returns the files, a merged one's entry
        replaced by the merge's; each merge is named in the answer's notes and "merged"."""
        moved = diff_tree(self.repo, base, tip)
        both = sorted(p for p, e in files.items() if p in moved and moved[p] != entry_state(e))
        merged, why = {}, {}
        for p in both:
            if p in MERGED_FILES:
                got, reason = self.merge_three(base, tip, p, files[p], moved[p])
                if got:
                    merged[p] = got
                else:
                    why[p] = reason
        both = [p for p in both if p not in merged]
        if both:
            for p, reason in sorted(why.items()):
                both[both.index(p)] = '%s (merged with the tip\'s and refused: %s)' % (p, reason)
            raise Refused('%s carries %s, which the directory\'s tip %s changed too since the base %s: merge '
                          'conservative-stack into your worktree and commit the merge; the coordinator then remakes '
                          'your directory (--remake), and you ask again (the seat never lays a file over a change of '
                          'the tip)' % (
                              whose, ', '.join(both[:20]) + (' and %d more' % (len(both) - 20) if len(both) > 20
                                                              else ''), tip[:12], base[:12]))
        if not merged:
            return files
        for p, e in sorted(merged.items()):
            self.merged.append({'path': p, 'whose': whose, 'theirs': moved[p][1], 'mine': files[p]['blob'],
                                'blob': e['blob'], 'mode': e['mode']})
        return dict(files, **merged)

    def tree_of(self, tip, files):
        """The git tree of the tip with the files laid over it, made through a temporary index in the seat's store:
        no commit, nothing written into the repository."""
        self.init_store()
        index = os.path.join(self.logdir, 'compose-%d.index' % time.monotonic_ns())
        env = dict(os.environ, GIT_INDEX_FILE=index)
        git(self.store, 'read-tree', tip, env=env)
        lines = ''.join(('0 %s\t%s\0' % (ZERO_ID, p) if e.get('removed') else '%s %s\t%s\0' % (e['mode'], e['blob'], p))
                        for p, e in sorted(files.items()))
        if lines:
            git(self.store, 'update-index', '-z', '--replace', '--index-info', env=env, data=lines)
        tree = git(self.store, 'write-tree', env=env).strip()
        os.remove(index)
        return tree

    def revision_files(self, rev, tip):
        """(its base, {path: file}) of a committed revision: its difference against its merge base with the tip."""
        base = git(self.repo, 'merge-base', rev, tip).strip()
        return base, {p: file_entry(p, c) for p, c in diff_tree(self.repo, base, rev).items()}

    def fill_submodules(self):
        """Each submodule of the copy whose directory is empty, filled from the same directory of the repository's
        checkout without its .git, as RULES section 10 fills a worktree's (rsync -a --exclude .git)."""
        for line in git(self.tree, 'ls-files', '-s', '-z').split('\0'):
            if not line.startswith(GITLINK + ' '):
                continue
            path = line.split('\t', 1)[1]
            dst = os.path.join(self.tree, path)
            if os.path.isdir(dst) and os.listdir(dst):
                continue
            src = os.path.join(self.repo, path)
            entries = sorted(e for e in os.listdir(src) if e != '.git') if os.path.isdir(src) else []
            if not entries:
                raise Refused('the submodule %s is empty in %s too: fill it there first' % (path, self.repo))
            os.makedirs(dst, exist_ok=True)
            for e in entries:
                clone_copy(os.path.join(src, e), os.path.join(dst, e))

    def put_back(self):
        """The directory's tree as the seat last laid it. Only the seat's runs write in it (a ctest, a test program,
        a page's program, a tool's output). What they left is not the package's and must neither stop its next
        request nor be built by it. First every untracked path git does not ignore is removed (a directory
        whole, also one a run left read-only; a link unlinked, never followed), and the directories that leaves empty;
        then the tracked files that differ from the index, listed again after that removal, are written again from the
        index (git checkout-index -f -u, a removed one too). In that order a tracked directory a run replaced by a file
        or a link is written again whole: the file or link goes first. Ignored files stay (the fuzz library's build
        directory build-fuzz/, __pycache__/ of the sgcl tree). Each path is named in the answer (DESIGN 1322)."""
        root = os.path.realpath(self.tree)
        new = [p for p in git(self.tree, 'ls-files', '--others', '--exclude-standard', '--directory', '-z').split('\0')
               if p]
        for p in new:
            full = os.path.join(root, p.rstrip('/'))
            # a path git listed under the copy; its parent resolved inside the copy, never followed out of it
            parent = os.path.realpath(os.path.dirname(full))
            if not tree_path_ok(p.rstrip('/')) or not (parent == root or parent.startswith(root + os.sep)):
                raise Refused('the directory %s holds %r, which the seat does not remove: the coordinator remakes '
                              'it (--remake)' % (self.entered, p))
            try:
                remove_tree(full)
            except OSError as e:
                raise Refused('the directory %s holds %s, which the seat could not remove (%s): the coordinator '
                              'remakes it (--remake)' % (self.entered, p, e))
            d = os.path.dirname(full)
            while d != root and os.path.isdir(d) and not os.path.islink(d) and not os.listdir(d):
                os.rmdir(d)
                d = os.path.dirname(d)
        git(self.tree, 'update-index', '-q', '--refresh', check=False)
        changed = [p for p in git(self.tree, 'diff-files', '--name-only', '-z').split('\0') if p]
        if changed:
            git(self.tree, 'checkout-index', '-f', '-u', '-q', '-z', '--stdin', data='\0'.join(changed) + '\0')
        if changed or new:
            self.put_back_paths.extend(['removed: ' + p for p in new] + ['written again: ' + p for p in changed])

    def lay(self, tree, tip):
        """The directory's tree moved to the tree: a lay a dead runner left half done finished first (read-tree
        --reset -u to the tree it was laying); put back as the seat last laid it (put_back, whose index refresh
        renews, once per made directory, the stat data a copy's index carries of its origin: the first lay of a made
        directory is refused 'not uptodate' without it, DESIGN 1343 fix 2); then only the files that differ written
        (git read-tree -m -u from the tree its index holds), HEAD pointed at the tip. The tree being laid is written
        down before the lay and cleared after."""
        st = read_state(self.home)
        if st.get('laying'):
            git(self.tree, 'read-tree', '--reset', '-u', st['laying'])
            self.save_state(laying=None, laid=st['laying'])
        start = time.monotonic()
        self.put_back()
        if not st.get('refreshed'):
            self.save_state(refreshed=True, refresh_seconds=round(time.monotonic() - start, 2))
        now = git(self.tree, 'write-tree').strip()
        if now != tree:
            self.save_state(laying=tree)
            git(self.tree, 'read-tree', '-m', '-u', now, tree)
        if git(self.tree, 'rev-parse', 'HEAD').strip() != tip:
            git(self.tree, 'update-ref', '--no-deref', 'HEAD', tip)
        self.fill_submodules()
        self.save_state(laying=None, laid=tree)
        self.laid = tree

    # --- one request -------------------------------------------------------------------------------------------

    def serve(self, rid, req):
        result = self.result_head(rid, req)
        self.logdir = os.path.join(self.dirs['logs'], rid)
        os.makedirs(self.logdir, exist_ok=True)
        self.step_no = 0
        self.laid = self.cur_tip = None
        self.put_back_paths = []
        self.merged = []       # the files of MERGED_FILES merged with the tip's (refuse_both_sides)
        self.configured = {}   # the build directories this request configured, and how
        try:
            action = req.get('action', 'build')
            if action not in ('build', 'drop', 'hold'):
                raise Refused('unknown action %r (build, drop or hold)%s' % (
                    action, '; a withdrawal is no request: tools/build_request.py --withdraw ID removes a request '
                            'still waiting in incoming/ (DESIGN 1373)' if action == 'withdraw' else
                    '; the build agent builds nothing for the gate and makes no merge (DESIGN 1343): the integration '
                    'request left it with the form of 1335' if action == 'integration' else ''))
            self.validate(req, action)
            if action == 'hold':
                self.serve_hold(rid, req, result)
            elif action == 'drop':
                self.serve_drop(req, result)
            else:
                self.serve_build(rid, req, result)
            if 'outcome' not in result:
                # the request's own steps alone: a follow of the base is the seat's work, which the request waits
                # for and never answers for (its failure is a note; round 1, D1)
                own = [s for s in result['steps'] if s.get('kind') != 'follow']
                result['outcome'] = 'ok' if all(s['ok'] for s in own) else 'failed'
            self.close_handover(result, req)
        except Refused as e:
            self.leave()
            # refused when nothing of the request's own ran: a follow of the base before it is the seat's work
            result['outcome'] = 'refused' if all(s.get('kind') == 'follow' for s in result['steps']) else 'failed'
            result['reason'] = str(e)
            self.drop_handover(result)
        except Exception as e:   # noqa: BLE001 - one request never ends the runner
            result['outcome'] = 'failed'
            result['reason'] = 'internal error of the seat, %s: %s' % (type(e).__name__, str(e)[:500])
            self.drop_handover(result)
            self.leave()   # a rename back that fails here stops the runner: the next start recovers the build path
        if self.merged:
            result['merged'] = self.merged
            result.setdefault('notes', []).append(
                '%s: changed by the package and by the tip since its base, merged with the tip\'s (DESIGN 1525): the '
                'composition holds the merge, which a test reading the file reads too' % ', '.join(
                    sorted({m['path'] for m in self.merged})))
        if self.put_back_paths:
            result['copy_put_back'] = self.put_back_paths
            result.setdefault('notes', []).append(
                'the directory held what a former run of the seat left there, put back before the files were laid '
                '(%d path(s), copy_put_back): none of it was built' % len(self.put_back_paths))
        result['finished'] = time.time()
        result['load_end'] = load()
        return result

    def validate(self, req, action):
        """Every field's type and form, before any work: a request that fails is refused, nothing done."""
        def fail(msg):
            raise Refused('a malformed request: %s' % msg)

        def name_list(v, what):
            if not isinstance(v, list) or not all(isinstance(t, str) and NAME.fullmatch(t) for t in v):
                fail('%s is a list of target names (%s)' % (what, NAME.pattern))

        def str_list(v, what):
            if not isinstance(v, list) or not all(isinstance(t, str) for t in v):
                fail('%s is a list of strings' % what)

        def number(v, what, low=1, high=None):
            if isinstance(v, bool) or not isinstance(v, int) or v < low or (high is not None and v > high):
                fail('%s is a whole number of at least %d%s' % (what, low, '' if high is None else
                                                                   ' and at most %d' % high))

        def commit(v, what):
            if not isinstance(v, str) or not OBJECT_ID.fullmatch(v):
                fail('%s is not a full commit id: %r' % (what, v))
            if git(self.repo, 'cat-file', '-t', v, check=False).strip() != 'commit':
                raise Refused('%s %s is no commit of the repository' % (what, v))
        if 'commit' in req and 'files' not in req:
            fail('a request of the old form (a commit, DESIGN 1303): the seat builds files now (DESIGN 1322); ask '
                 'again with this checkout\'s tools/build_request.py')
        if req.get('version') != VERSION:
            fail('"version" %r: this runner reads version %d (tools/build_request.py of the same checkout)' % (
                req.get('version'), VERSION))
        known = {'build': {'version', 'action', 'id', 'branch', 'base', 'files', 'source', 'preset', 'jobs',
                           'targets', 'hand', 'runs', 'review_probe', 'submitted', 'build_cap', 'remake', 'priority',
                           'piece'},
                 'drop': {'version', 'action', 'id', 'branch', 'submitted', 'priority'},
                 'hold': {'version', 'action', 'id', 'branch', 'cap', 'submitted'}}[action]
        if action == 'build' and 'scratch' in req:
            fail('"scratch", a separate copy of round 0 of DESIGN 1322, is gone (DESIGN 1329): a reviewer\'s probe '
                 'builds in the package\'s own copy ("review_probe"; tools/build_request.py --revision B --file)')
        extra = sorted(set(req) - known)
        if extra:
            fail('unknown field(s) %s for %s' % (', '.join(extra), action))
        if not isinstance(req.get('branch'), str) or not BRANCH.fullmatch(req['branch']) or \
                '..' in req['branch'] or req['branch'].endswith(('/', '.lock')):
            fail('"branch" is a branch name (%s)' % BRANCH.pattern)
        if not isinstance(req.get('priority', False), bool):
            fail('"priority" is true or false')
        if action == 'hold':
            number(req.get('cap'), '"cap" of a hold (seconds)', 1, BUILD_CAP)
            return
        if action == 'drop':
            return
        for key in ('base', 'files', 'preset', 'jobs', 'runs'):
            if key not in req:
                fail('no "%s"' % key)
        commit(req['base'], '"base"')
        if not isinstance(req['files'], list):
            fail('"files" is a list')
        seen = set()
        for f in req['files']:
            if not isinstance(f, dict) or not tree_path_ok(f.get('path')):
                fail('a file is {"path", "mode", "blob"} or {"path", "removed": true}, its path relative and '
                     'inside the tree: %r' % (f,))
            if f['path'] in seen:
                fail('the file %s is named twice' % f['path'])
            seen.add(f['path'])
            if f.get('removed') is True:
                if set(f) != {'path', 'removed'}:
                    fail('the removed file %s carries other fields' % f['path'])
            elif set(f) != {'path', 'mode', 'blob'} or f['mode'] not in FILE_MODES or \
                    not isinstance(f['blob'], str) or not OBJECT_ID.fullmatch(f['blob']):
                fail('the file %s is not {"path", "mode" (%s), "blob" (a full blob id)}' % (
                    f['path'], ', '.join(FILE_MODES)))
        if 'source' in req and (not isinstance(req['source'], dict) or
                                not all(isinstance(k, str) and isinstance(v, str) for k, v in req['source'].items())):
            fail('"source" is an object of strings')
        if not isinstance(req.get('review_probe', False), bool):
            fail('"review_probe" is true or false')
        if not isinstance(req.get('remake', False), bool):
            fail('"remake" is true or false')
        if req.get('remake') and req.get('review_probe'):
            fail('a reviewer\'s probe never remakes the package\'s directory')
        if 'piece' in req:
            pc = req['piece']
            if not isinstance(pc, dict) or set(pc) != {'of', 'index', 'count', 'configuration', 'last'} or \
                    not isinstance(pc['of'], str) or rid_package(pc['of']) is None or \
                    not isinstance(pc['configuration'], str) or not NAME.fullmatch(pc['configuration']) or \
                    not isinstance(pc['last'], bool):
                fail('"piece" is {"of": the id of a request for all, "index", "count", "configuration", "last"}')
            number(pc['count'], '"piece" "count"')
            number(pc['index'], '"piece" "index"', 0, pc['count'] - 1)
            if ALL_TARGET in req.get('targets', []) or req.get('remake') or req.get('review_probe'):
                fail('a piece of a request for all names its configuration\'s targets, never all, and neither '
                     'remakes nor probes')
        if not isinstance(req['preset'], str) or not NAME.fullmatch(req['preset']) or req['preset'] in ('.', '..'):
            fail('"preset" is not a preset name: %r' % (req['preset'],))
        number(req['jobs'], '"jobs"')
        if 'build_cap' in req:
            number(req['build_cap'], '"build_cap"', 1, BUILD_CAP)
        name_list(req.get('targets', []), '"targets"')
        name_list(req.get('hand', []), '"hand"')
        if not isinstance(req['runs'], list):
            fail('"runs" is a list')
        fields = {'test': {'program', 'filter', 'args'}, 'fuzz': {'harness'},
                  'old_code': {'program', 'filter', 'files', 'run', 'args', 'revision'},
                  'measure': {'program', 'cases', 'fields', 'runs', 'warmup', 'files'}, 'pages': {'pages'},
                  'probe': {'name', 'source', 'flags'}, 'check': {'check'}, 'compile_time': {'sources'},
                  'ctest': {'name'}}
        need = {'test': ('program',), 'fuzz': ('harness',), 'old_code': ('program',), 'measure': ('program',),
                'pages': ('pages',), 'probe': ('source',), 'check': ('check',), 'compile_time': ('sources',),
                'ctest': ('name',)}
        for i, run in enumerate(req['runs']):
            if not isinstance(run, dict):
                fail('run %d is not an object' % i)
            kind = run.get('kind')
            if kind not in KINDS:
                fail('run %d: unknown kind %r (one of %s)' % (i, kind, ', '.join(KINDS)))
            extra = sorted(set(run) - fields[kind] - {'kind', 'cap'})
            if extra:
                fail('run %d (%s): unknown field(s) %s' % (i, kind, ', '.join(extra)))
            for key in need[kind]:
                if key not in run:
                    fail('run %d (%s): no "%s"' % (i, kind, key))
            if 'cap' in run:
                number(run['cap'], 'run %d: "cap" (seconds)' % i, 1, BUILD_CAP)
            if 'program' in run:
                name_list([run['program']], 'run %d: "program"' % i)
            if 'filter' in run and not isinstance(run['filter'], str):
                fail('run %d: "filter" is a string' % i)
            if 'args' in run:
                str_list(run['args'], 'run %d: "args"' % i)
            for key in ('runs', 'warmup'):
                if key in run:
                    number(run[key], 'run %d: "%s"' % (i, key), 0 if key == 'warmup' else 1, 100)
            if 'run' in run and not isinstance(run['run'], bool):
                fail('run %d: "run" is true or false' % i)
            if 'revision' in run:
                commit(run['revision'], 'run %d: "revision"' % i)
            if 'files' in run:
                str_list(run['files'], 'run %d: "files"' % i)
                for f in run['files']:
                    if kind == 'measure':
                        why = measure_file_problem(f)   # side A's benchmark sources (DESIGN 1373)
                        if why:
                            fail('run %d: %s' % (i, why))
                    elif not TREE_PATH.fullmatch(f) or '..' in f.split('/') or not f.startswith('tests/'):
                        fail('run %d: file %r is not a path under tests/' % (i, f))
            if kind == 'fuzz':
                h = run['harness']
                if not isinstance(h, str) or not TREE_PATH.fullmatch(h) or '..' in h.split('/') or \
                        not h.startswith('tests/') or not h.endswith('.cpp'):
                    fail('run %d: "harness" is a .cpp file under tests/' % i)
            if kind == 'pages':
                str_list(run['pages'], 'run %d: "pages"' % i)
                for page in run['pages']:
                    if not TREE_PATH.fullmatch(page) or '..' in page.split('/') or not page.endswith('.md') or \
                            not (page.startswith('docs/') or page == 'README.md'):
                        fail('run %d: page %r is not a .md file under docs/ (or README.md)' % (i, page))
            if kind == 'measure':
                if 'fields' in run:
                    name_list(run['fields'], 'run %d: "fields"' % i)
                if 'cases' in run:
                    if not isinstance(run['cases'], list) or not all(
                            isinstance(c, dict) and set(c) <= {'name', 'args'} and isinstance(c.get('name'), str)
                            and NAME.fullmatch(c['name']) for c in run['cases']):
                        fail('run %d: "cases" is a list of {"name", "args"}' % i)
                    for c in run['cases']:
                        str_list(c.get('args', []), 'run %d: a case\'s "args"' % i)
                if bool(run.get('cases')) != bool(run.get('fields')):
                    fail('run %d (measure): cases to run need "fields", and fields need cases' % i)
            if kind == 'probe':
                if not isinstance(run['source'], str):
                    fail('run %d: "source" is the text of a C++ file' % i)
                if 'name' in run and (not isinstance(run['name'], str) or not NAME.fullmatch(run['name'])):
                    fail('run %d: "name" is a file name' % i)
                str_list(run.get('flags', []), 'run %d: "flags"' % i)
                for fl in run.get('flags', []):
                    if not PROBE_FLAG.fullmatch(fl):
                        fail('run %d: probe flag %r is not one of -DNAME[=VALUE], -O0..-O3, -g' % (i, fl))
            if kind == 'check' and run['check'] not in CHECKS:
                fail('run %d: unknown check %r (one of %s)' % (i, run['check'], ', '.join(CHECKS)))
            if kind == 'compile_time':
                str_list(run['sources'], 'run %d: "sources"' % i)
                if not run['sources']:
                    fail('run %d: "sources" names no header or unit' % i)
                for s in run['sources']:
                    if not TREE_PATH.fullmatch(s) or '..' in s.split('/') or \
                            not s.endswith(HEADER_SUFFIXES + UNIT_SUFFIXES):
                        fail('run %d: source %r is not the path of a header or unit inside the tree' % (i, s))
            if kind == 'ctest' and (not isinstance(run['name'], str) or not NAME.fullmatch(run['name'])):
                fail('run %d: "name" is a ctest entry\'s name (%s)' % (i, NAME.pattern))
        if len({tuple(sorted(r.get('files', []))) for r in req['runs'] if r['kind'] == 'measure'}) > 1:
            fail('the measure runs of one request name different benchmark files: side A is one composition of a '
                 'request (A-tree/), so every measure run of it lays the same files')
        if not req['runs'] and not req.get('targets') and not req.get('hand'):
            fail('the request names nothing to build or run (a target, a program to hand over, a run): the seat '
                 'never builds every target unasked')

    def jobs(self, req):
        return min(req['jobs'], self.max_jobs) if self.max_jobs else req['jobs']

    def serve_hold(self, rid, req, result):
        """Holds the queue: no build starts until <queue>/release/<id> is written (tools/build_request.py
        --release ID) or the hold's cap has passed. It runs nothing."""
        start = time.monotonic()
        release = os.path.join(self.dirs['release'], rid)
        while not os.path.exists(release) and not STOP and time.monotonic() - start < req['cap']:
            time.sleep(min(self.poll, 0.5))
        released = os.path.exists(release)
        if released:
            os.remove(release)
        seconds = round(time.monotonic() - start, 2)
        result['steps'].append({'name': 'hold', 'kind': 'hold', 'ok': True, 'exit': 0, 'seconds': seconds,
                                'timed_out': not released, 'log': None, 'failing': [], 'released': released})
        result['reason'] = 'released after %.1f s' % seconds if released else \
            'its cap of %d s passed without a release' % req['cap']

    def serve_drop(self, req, result):
        """What a package owns (DESIGN 1343): its directories of every configuration and kind, the hand-over
        directories of its requests and the payloads of those answered. The merge gate drops a package at its end
        (merge_pkg.sh step 13)."""
        branch = req['branch']
        start = time.monotonic()
        # a request for all of the package still served in pieces: its waiting piece withdrawn by the drop, and the
        # request answered at once, the rest cancelled (DESIGN 1525)
        for name in sorted(os.listdir(self.dirs['split'])):
            path = os.path.join(self.dirs['split'], name)
            try:
                with open(path) as f:
                    record = json.load(f)
            except (OSError, ValueError):
                continue
            if record.get('request', {}).get('branch') != branch:
                continue
            piece = record['current']
            waiting = os.path.join(self.dirs['incoming'], piece['id'] + '.json')
            res = os.path.join(self.dirs['results'], piece['id'] + '.json')
            # a piece in done/ without its answer is one a client is withdrawing (advance_splits): answered here too
            withdrawing = not os.path.exists(res) and os.path.exists(os.path.join(self.dirs['done'],
                                                                                  piece['id'] + '.json'))
            if os.path.exists(waiting) or withdrawing:
                if not withdrawing:
                    os.replace(waiting, os.path.join(self.dirs['done'], piece['id'] + '.json'))
                head = self.result_head(piece['id'], piece)
                head.update(outcome='withdrawn', finished=time.time(), withdrawn_by='the drop of %s' % branch,
                            reason='withdrawn by the drop of its package before it was served: nothing done')
                write_whole(os.path.join(self.dirs['results'], piece['id'] + '.json'), head)
            self.answer_split(record)
        removed, kb, others = [], 0, []
        safe = package_id_part(branch)
        pkg = os.path.join(self.dirs_root, safe)
        if os.path.isdir(pkg):
            for home in [h for h in self.all_directories(with_state=False) if h.startswith(pkg + os.sep)]:
                owner = read_state(home).get('package') if os.path.exists(os.path.join(home, 'state.json')) \
                    else None
                if owner not in (None, branch):
                    others.append(home)   # another branch of the same directory name (round 1, D9): not its
                    continue
                kb += du_kb(home)
                self.remove_directory(home)
                removed.append(home)
            if os.path.isdir(pkg) and not os.listdir(pkg):
                os.rmdir(pkg)
        for rid in sorted(os.listdir(self.dirs['payload'])):
            waiting = any(os.path.exists(os.path.join(self.dirs[k], rid + '.json')) for k in ('incoming', 'active'))
            if not waiting and rid_package(rid) == safe:
                d = os.path.join(self.dirs['payload'], rid)
                kb += du_kb(d)
                shutil.rmtree(d, ignore_errors=True)
                removed.append(d)
        for rid in sorted(os.listdir(self.dirs['handover'])):
            d = os.path.join(self.dirs['handover'], rid)
            try:
                with open(os.path.join(d, 'handover.json')) as f:
                    owner = json.load(f).get('branch')
            except (OSError, ValueError, AttributeError):
                continue
            if owner == branch:
                kb += du_kb(d)
                shutil.rmtree(d, ignore_errors=True)
                removed.append(d)
        left = [p for p in removed if os.path.exists(p)]
        result['removed'] = removed
        result['freed_kb'] = kb
        result['steps'].append({'name': 'drop %s' % branch, 'kind': 'drop', 'ok': not left, 'exit': 0 if not left
                                else 1, 'seconds': round(time.monotonic() - start, 2), 'timed_out': False,
                                'log': None, 'failing': ['not removed: %s' % p for p in left]})
        result['reason'] = ('%s dropped: %d director%s removed, %d KB by du (a clone counts whole)' % (
            branch, len(removed), 'y' if len(removed) == 1 else 'ies', kb)) if removed else \
            'the seat holds nothing of %s' % branch
        if others:
            result['kept_of_another_package'] = others
            result.setdefault('notes', []).append(
                'kept: %s, of another branch whose directory has the same name' % ', '.join(others))

    def is_ancestor(self, a, b):
        return subprocess.run(['git', '-C', self.repo, 'merge-base', '--is-ancestor', a, b], capture_output=True,
                              env=git_env()).returncode == 0

    def request_targets(self, req):
        """What the request builds, but a ctest entry's (read from the configure): its targets, the programs it hands
        over or runs, what its probes, pages and checks need."""
        targets = list(req.get('targets', []))
        for prog in req.get('hand', []):
            if prog not in targets:
                targets.append(prog)
        for run in req['runs']:
            if run['kind'] in ('test', 'measure', 'old_code') and run['program'] not in targets:
                targets.append(run['program'])
            if run['kind'] == 'probe':
                targets += [t for t in ('sgcl', 'sgcl_tables') if t not in targets]
            if run['kind'] == 'pages':
                targets += [t for t in PAGES_TARGETS if t not in targets]
            if run['kind'] == 'check':
                targets += [t for t in CHECKS[run['check']]['targets'] if t not in targets]
        return targets

    def own_directory(self, rid, req, result, files):
        """The package's directory of the request's configuration, made from the base when the package first asks
        for that configuration, the base followed first (DESIGN 1339, 1343). It does not follow the tip: a request
        whose base is not in the directory's tip (the package merged conservative-stack since the directory was
        made) is refused, naming both, unless the coordinator asks for its remake ("remake"); a request of the tip's
        own branch remakes it by itself. Returns (the directory, its state)."""
        branch, base, preset = req['branch'], req['base'], req['preset']
        own = self.directory(branch, preset, 'package')
        notes = result.setdefault('notes', [])
        st = read_state(own) if os.path.exists(os.path.join(own, 'state.json')) else None
        if st and st.get('package') != branch:
            # two branches whose names differ only in characters a directory's name writes '_' (or past its 60th)
            # name one directory: the second is refused, never built in or dropped through the first's (round 1, D9)
            raise Refused('the directory %s is the package %s\'s, and %s names the same directory (a package\'s '
                          'directory is named by its branch, every character but a letter, a digit and ._- written '
                          '_, at most 60 of them): the seat builds %s only once %s is dropped (--drop), or from a '
                          'branch of another name' % (os.path.dirname(os.path.dirname(own)), st.get('package'),
                                                      branch, branch, st.get('package')))
        remake = req.get('remake') is True
        if st and not remake and not self.is_ancestor(base, st['tip']):
            if branch != self.tip_ref:
                raise Refused(
                    'the base of %s, %s, is not in the tip its directory of %s was made at, %s: the package merged '
                    'conservative-stack since, and its files are counted against another base than the directory\'s. '
                    'The seat never builds them over the old tip (DESIGN 1343). The coordinator remakes the '
                    'directory from the tip: SGCL_BUILD_SEAT_COORDINATOR=1 python3 -I tools/build_request.py '
                    '--remake ... from the package\'s worktree (the merge gate does at its step 5b)' % (
                        branch, base[:12], preset, st['tip'][:12]))
            remake = True
            notes.append('the tip\'s own branch moved past its directory (%s): remade' % st['tip'][:12])
        if remake:
            gone = []
            for kind in DIRECTORY_KINDS:
                d = self.directory(branch, preset, kind)
                if os.path.isdir(d):
                    self.remove_directory(d)
                    gone.append(d)
            result['remade'] = {'removed': gone, 'old_tip': st['tip'] if st else None}
            st = None
        if st is None:
            # the base's targets are the request's that the tip has (follow): never the request's outcome
            step = self.follow(preset, self.request_targets(req), self.rid, jobs=req['jobs'])
            if step:
                result['steps'].append(step)
            if STOP:
                # a stop during the follow: no directory is made from a base whose build was ended; the request
                # goes back to the queue whole (serve_forever) and the next start follows again (round 1, D4)
                raise Refused('the runner was asked to stop while it followed the base: no directory made')
            bst = read_state(self.base)
            btip = bst['tip']
            base_built = self.built_at(bst.get('presets', {}).get(preset, {})) == btip
            if step and not base_built:
                notes.append('the base\'s build of %s at the tip %s failed (the seat\'s step, not this request\'s: '
                             'its outcome does not count it; the base is followed again at the next directory made '
                             'of %s): the directory is made from the base as it stands, and the request builds '
                             'what it needs of the rest itself' % (preset, btip[:12], preset))
            if not self.is_ancestor(base, btip):
                raise Refused('the base of %s, %s, is not in the tip %s: no directory is made' % (
                    branch, base[:12], btip[:12]))
            seconds = self.make_directory(self.base, own, {'package': branch, 'preset': preset, 'kind': 'package',
                                                           'base_built': base_built})
            st = read_state(own)
            result['directory_made'] = {'dir': own, 'from': self.base, 'tip': st['tip'], 'seconds': seconds,
                                        'copy_mode': self.copy_mode, 'base_built': base_built}
        return own, st

    def side_directory(self, own, branch, preset, kind, result):
        """A directory over the package's tip beside its own (DESIGN 1373), its tip the package's directory's: tip
        (side A of a measurement) and old (the old code) made from the base, where the package's own files are not
        (the tip's code is what they build: the base, at that tip or past it, is the nearer start; the package's
        directory when the base holds no build of the configuration); aside (a compile time's two sides) and probe
        (a reviewer's) from the package's directory. tip, old and aside are kept while their tip is the package's,
        until its end or remake; a probe is made for its request and removed after it."""
        home = self.directory(branch, preset, kind)
        st = read_state(own)
        if kind != 'probe' and os.path.exists(os.path.join(home, 'state.json')) and \
                read_state(home).get('tip') == st.get('tip'):
            return home
        src = own
        if kind in FROM_BASE and os.environ.get('SGCL_BUILD_SEAT_TEST_SIDE_FROM') != 'package' and \
                os.path.exists(os.path.join(self.base, 'state.json')) and \
                os.path.isdir(os.path.join(self.base, 'build', preset)):
            src = self.base   # the test hook above measures the other start (build_seat_test, case 98c)
        from_tip = read_state(src).get('tip')
        seconds = self.make_directory(src, home, {'package': branch, 'preset': preset, 'kind': kind,
                                                  'tip': st.get('tip'), 'tip_tree': st.get('tip_tree')})
        result.setdefault('directories_made', []).append({'dir': home, 'kind': kind, 'from': src,
                                                          'from_tip': from_tip, 'seconds': seconds})
        return home

    # --- a request for all, split into its configurations (DESIGN 1524, 1525) -----------------------------------

    def split_all(self, rid, req, result):
        """A request that names all: the package's directory made or followed as for any request, the composition
        laid and configured, the configurations read from the build graph (configurations), and the first of them
        queued as a single request of its own (queue_piece); the rest are queued one at a time as each is answered
        (advance_splits), so that a request of another package that arrives meanwhile waits for one piece at most.
        The variants go first, the main configuration last with the request's programs and runs. Nothing is built
        here. Returns with result["split"] set once the record and the first piece are written; any other end is
        the request's answer (a refusal, the configure or the graph that fails)."""
        branch, base, preset = req['branch'], req['base'], req['preset']
        self.rid = rid
        if req.get('review_probe'):
            raise Refused('a reviewer\'s probe names the programs it builds (--hand, --target): a request for all is '
                          'split into the configurations of the package\'s own directory, where a probe never builds')
        files = {f['path']: f for f in req['files']}
        imported = self.import_blobs(rid, req['files'])
        own, st = self.own_directory(rid, req, result, files)
        tip = st['tip']
        files = self.refuse_both_sides(base, tip, files, '%s (base %s)' % (branch, base[:12]))
        tree = self.tree_of(tip, files)
        comp = {'tip': tip, 'tip_now': self.tip(), 'base': base, 'package': branch, 'review_probe': False,
                'directory': own, 'tree': tree, 'files': [files[p] for p in sorted(files)], 'blobs_written': imported,
                'objects': os.path.join(self.store, 'objects')}
        if req.get('source'):
            comp['source'] = req['source']
        result['composition'] = comp
        self.cur_tip = tip
        self.cur_plugin = self.plugin(tip)
        start = time.monotonic()
        step = {'name': 'split %s' % ALL_TARGET, 'kind': 'split', 'ok': False, 'exit': None, 'timed_out': False,
                'failing': []}
        self.enter(own, rid)
        try:
            self.lay(tree, tip)
            bdir = os.path.join(self.home, 'build', preset)
            log = self.log_path('configure for the split')
            step['log'] = log
            how, code = self.configure(self.tree, preset, bdir, log)
            step.update(configure=how, exit=code)
            confs = None
            if code != 0:
                with open(log, errors='replace') as f:
                    text = f.read()
                step['failing'] = failing_lines(text, r'CMake Error|error:') or text.splitlines()[-20:]
            else:
                confs, why = configurations(bdir)
                if confs is None:
                    step['failing'] = [why]
            self.finish(req, rid, tip, base, tree)
        finally:
            self.leave()
        step['seconds'] = round(time.monotonic() - start, 2)
        result['steps'].append(step)
        if not confs:
            result['reason'] = 'the request for %s was not split: %s' % (ALL_TARGET, '; '.join(step['failing'][:3]))
            return
        step.update(ok=True, configurations=[{'configuration': c['configuration'], 'targets': len(c['targets']),
                                              'main': c['main']} for c in confs])
        if STOP:
            return   # put back whole by serve_forever: no record, no piece
        head = dict(result)
        record = {'id': rid, 'request': req, 'head': head, 'configurations': confs, 'pieces': []}
        self.queue_piece(record, 0)
        result['split_queued'] = True

    def queue_piece(self, record, i):
        """The configuration i of a split request queued as a single request of its own, with a new id (the time it
        is queued: it waits behind every request that arrived before it). The record, written first, names it, so
        that a runner that dies between the two queues it again (advance_splits)."""
        req, confs = record['request'], record['configurations']
        conf = confs[i]
        last = i == len(confs) - 1
        # no piece carries the request's priority: a priority brings the split alone forward, and the pieces queue
        # like any package's request, so that others are served between them (DESIGN 1525, round 1, D1)
        piece = {k: v for k, v in req.items() if k not in ('id', 'remake', 'priority')}
        asked = [t for t in req.get('targets', []) if t != ALL_TARGET]
        piece['targets'] = conf['targets'] + ([t for t in asked if t not in conf['targets']] if last else [])
        if not last:   # the programs and runs of the request go with the main configuration, built last
            piece['hand'], piece['runs'] = [], []
        piece['piece'] = {'of': record['id'], 'index': i, 'count': len(confs),
                          'configuration': conf['configuration'], 'last': last}
        pid = '%020d-%s-%d' % (time.time_ns(), package_id_part(req['branch']), os.getpid())
        piece['id'] = pid
        record['pieces'].append({'id': pid, 'configuration': conf['configuration'], 'index': i,
                                 'queued': time.time()})
        record['current'] = piece
        write_whole(os.path.join(self.dirs['split'], record['id'] + '.json'), record)
        write_whole(os.path.join(self.dirs['incoming'], pid + '.json'), piece)

    def advance_splits(self):
        """Every split request whose piece in flight was answered: the next piece queued after an ok one, the
        request answered after its last piece or at the first piece that was not ok (the rest cancelled, never
        queued). A piece that is neither waiting, in flight, withdrawn nor answered (a runner died between the record
        and the piece) is queued again. A piece in done/ without its answer is being withdrawn: the client renames it
        there first (the rename the runner's own into active/ cannot also win) and writes its answer after; it is
        never queued again, and a withdrawal whose client died before the answer is answered here after
        WITHDRAW_GRACE seconds (DESIGN 1525, round 1, D2)."""
        for name in sorted(os.listdir(self.dirs['split'])):
            if not name.endswith('.json') or name.startswith('.'):
                continue
            path = os.path.join(self.dirs['split'], name)
            try:
                with open(path) as f:
                    record = json.load(f)
            except (OSError, ValueError):
                continue
            piece = record['current']
            pid = piece['id']
            res = os.path.join(self.dirs['results'], pid + '.json')
            if not os.path.exists(res):
                gone = os.path.join(self.dirs['done'], pid + '.json')
                if os.path.exists(gone):
                    try:
                        age = time.time() - os.stat(gone).st_mtime
                    except OSError:
                        continue
                    if age >= WITHDRAW_GRACE and not os.path.exists(res):
                        write_whole(res, {'version': VERSION, 'id': pid, 'branch': piece.get('branch'),
                                          'outcome': 'withdrawn', 'started': None, 'finished': time.time(),
                                          'steps': [], 'reason': 'withdrawn from incoming/; the withdrawing client '
                                          'wrote no answer within %d s, so the seat wrote this one' % WITHDRAW_GRACE})
                    continue
                if not any(os.path.exists(os.path.join(self.dirs[k], pid + '.json')) for k in ('incoming', 'active')):
                    write_whole(os.path.join(self.dirs['incoming'], pid + '.json'), piece)
                continue
            try:
                with open(res) as f:
                    answered = json.load(f)
            except (OSError, ValueError):
                continue
            i = piece['piece']['index']
            if answered.get('outcome') == 'ok' and i + 1 < len(record['configurations']):
                self.queue_piece(record, i + 1)
                continue
            self.answer_split(record)

    def between_pieces(self, record):
        """The requests of the split request's package served in its directory between its first piece and its last
        (another composition laid there, or a remake), each named with what it did: what makes the earlier pieces'
        objects older than the files the next piece lays back."""
        ids = {p['id'] for p in record['pieces']}
        pkg = package_id_part(record['request']['branch'])
        lo = record['pieces'][0]['id'].split('-', 1)[0] if record['pieces'] else None
        try:
            with open(os.path.join(self.dirs['results'], record['pieces'][-1]['id'] + '.json')) as f:
                last_start = json.load(f).get('started') or 0
        except (OSError, ValueError, IndexError):
            return []
        out = []
        for n in sorted(os.listdir(self.dirs['results'])):
            rid = n[:-5]
            if not n.endswith('.json') or rid in ids or rid == record['id'] or rid_package(rid) != pkg or \
                    not lo or rid.split('-', 1)[0] < lo:
                continue
            try:
                with open(os.path.join(self.dirs['results'], n)) as f:
                    got = json.load(f)
            except (OSError, ValueError):
                continue
            if got.get('preset') != record['request'].get('preset') or got.get('review_probe') or \
                    got.get('action', 'build') != 'build' or 'composition' not in got or \
                    not (got.get('started') or 0) < last_start:
                continue
            out.append('%s (%s)' % (rid, 'a remake of the directory' if got.get('remake') else
                                    'another composition of the package laid there'))
        return out

    def answer_split(self, record):
        """The one answer of a split request (DESIGN 1525 point 5): ok once every configuration built, else at the
        first piece that was not ok, naming the configurations built, the one that failed with its steps and
        reason as a failed request gives them, and those cancelled (never queued: nothing of them is in the
        directory). Its steps are the split's and every piece's, each piece's marked with its configuration; its
        hand-over the main configuration's."""
        rid = record['id']
        result = dict(record['head'])
        result['steps'] = list(result.get('steps', []))
        notes = list(result.get('notes', []))
        built, pieces, failed = [], [], None
        seen_notes = set(result.get('notes', []))
        for p in record['pieces']:
            try:
                with open(os.path.join(self.dirs['results'], p['id'] + '.json')) as f:
                    got = json.load(f)
            except (OSError, ValueError):
                got = {'outcome': 'failed', 'reason': 'its answer does not read', 'steps': []}
            units = sum(s.get('units') or 0 for s in got.get('steps', []) if s.get('kind') == 'build')
            pieces.append({'id': p['id'], 'configuration': p['configuration'], 'outcome': got.get('outcome'),
                           'queued': p.get('queued'), 'started': got.get('started'), 'finished': got.get('finished'),
                           'units': units})
            for s in got.get('steps', []):
                result['steps'].append(dict(s, configuration=p['configuration']))
            for n in got.get('notes', []):   # a note every piece gives alike (the merge of the log) stands once
                if n not in seen_notes:
                    seen_notes.add(n)
                    notes.append('%s: %s' % (p['configuration'], n))
            if got.get('merged'):
                result['merged'] = got['merged']
            if got.get('outcome') == 'ok':
                built.append(p['configuration'])
                if got.get('handover'):
                    result['handover'] = got['handover']
            else:
                failed = (p['configuration'], got)
        names = [c['configuration'] for c in record['configurations']]
        done = {p['configuration'] for p in record['pieces']}
        cancelled = [n for n in names if n not in done]
        result['pieces'] = pieces
        result['split'] = {'configurations': names, 'built': built,
                           'failed': failed[0] if failed else None, 'cancelled': cancelled}
        if failed:
            name, got = failed
            result['outcome'] = 'withdrawn' if got.get('outcome') == 'withdrawn' else 'failed'
            req = record['request']
            if got.get('not_run'):
                result['not_run'] = got['not_run']
            elif cancelled:   # the request's runs and hand-overs went with the main configuration, never built
                result['not_run'] = ['%s' % (('check %s' % r['check']) if r['kind'] == 'check' else
                                             ('ctest %s' % r['name']) if r['kind'] == 'ctest' else
                                             ('%s %s' % (r['kind'], r.get('program') or r.get('harness') or
                                                         r.get('name') or '')).strip())
                                     for r in req.get('runs', [])] + ['hand %s' % h for h in req.get('hand', [])]
                if not result['not_run']:
                    del result['not_run']
            reason = got.get('reason') or 'see its steps'
            between = self.between_pieces(record)
            if between and any(s.get('kind') == 'complete' and not s.get('ok') for s in got.get('steps', [])):
                # the step "nothing of all left" failed because the directory changed under the split, not because
                # the configurations missed an output (DESIGN 1525, round 1, D4)
                reason = 'the package\'s directory changed under the split, so the earlier pieces\' objects are no ' \
                         'longer current: %s; ask for all again' % '; '.join(between)
            result['reason'] = 'the configuration %s %s: %s; built: %s; cancelled: %s' % (
                name, 'was withdrawn' if result['outcome'] == 'withdrawn' else 'failed (%s)' % got.get('outcome'),
                reason, ', '.join(built) or 'none', ', '.join(cancelled) or 'none')
        else:
            result['outcome'] = 'ok'
            result['reason'] = 'every configuration of %s built, the main one last: %s' % (ALL_TARGET, ', '.join(built))
        if notes:
            result['notes'] = notes
        result['finished'] = time.time()
        result['load_end'] = load()
        write_whole(os.path.join(self.dirs['results'], rid + '.json'), result)
        write_whole(os.path.join(self.dirs['done'], rid + '.json'), record['request'])
        os.remove(os.path.join(self.dirs['split'], rid + '.json'))
        self.write_held()

    def serve_build(self, rid, req, result):
        branch, base, preset = req['branch'], req['base'], req['preset']
        if ALL_TARGET in req.get('targets', []) and 'piece' not in req:
            return self.split_all(rid, req, result)
        self.rid = rid
        files = {f['path']: f for f in req['files']}
        for run in req['runs']:
            strange = [p for p in run.get('files', []) if run['kind'] == 'measure' and p not in files]
            if strange:
                raise Refused('measure: %s is no file the request carries: side A takes benchmark sources of the '
                              'package\'s set alone (--measure-file)' % ', '.join(strange))
        imported = self.import_blobs(rid, req['files'])
        own, st = self.own_directory(rid, req, result, files)
        tip = st['tip']
        files = self.refuse_both_sides(base, tip, files, '%s (base %s)' % (branch, base[:12]))
        tree = self.tree_of(tip, files)
        tip_tree = self.tree_of_commit(tip)
        self.cur_tip = tip
        probe = bool(req.get('review_probe'))
        comp = {'tip': tip, 'tip_now': self.tip(), 'base': base, 'package': branch, 'review_probe': probe,
                'directory': own, 'tree': tree, 'files': [files[p] for p in sorted(files)], 'blobs_written': imported,
                'objects': os.path.join(self.store, 'objects')}
        if req.get('source'):
            comp['source'] = req['source']
        result['composition'] = comp
        if not files:
            result.setdefault('notes', []).append('the request carries no file: the tip alone')
        if comp['tip_now'] != tip:
            result.setdefault('notes', []).append(
                'built over the tip of the package\'s directory, %s; conservative-stack is at %s now (a directory '
                'does not follow the tip: DESIGN 1343)' % (tip[:12], comp['tip_now'][:12]))
        self.cur_plugin = self.plugin(tip)
        if self.cur_plugin:
            comp['plugin'] = {'path': self.cur_plugin['path'], 'from_tip': tip,
                              'source_tree': self.cur_plugin['source']}
        runs = req['runs']
        home = own
        if probe:
            # a reviewer's probe: a directory made from the package's, removed after the request; the package's own
            # directory is not touched (DESIGN 1343)
            home = self.side_directory(own, branch, preset, 'probe', result)
            comp['directory'] = home
        try:
            # the other compositions over the package's tip, each in a directory of its own laid with its kind of
            # composition alone, and handed over at once (A_<P>, old_<P>): side A in the tip directory, its programs
            # kept there; the new tests over the old code in the old directory; a compile time's two sides in the
            # aside directory (DESIGN 1373). The package's own directory keeps its composition
            if any(r['kind'] == 'measure' for r in runs):
                if not self.side_a(rid, req, result, own, files, tip, tip_tree):
                    return
            olds = [r for r in runs if r['kind'] == 'old_code']
            if olds:
                comp['old_side'] = self.side_directory(own, branch, preset, 'old', result)
                self.enter(comp['old_side'], rid)
                try:
                    bdir = os.path.join(self.home, 'build', preset)
                    for run in olds:
                        old, about = self.old_code_files(run, files, tip)
                        self.lay(self.tree_of(tip, old), tip)
                        result['steps'].extend(self.run_old_code(rid, req, bdir, run, about, result))
                    self.finish(req, rid, tip, base, self.laid)
                finally:
                    self.leave()
            times = [r for r in runs if r['kind'] == 'compile_time']
            if times:
                comp['aside'] = self.side_directory(own, branch, preset, 'aside', result)
                self.enter(comp['aside'], rid)
                try:
                    bdir = os.path.join(self.home, 'build', preset)
                    for run in times:
                        result['steps'].append(self.run_compile_time(req, bdir, run, tip, tip_tree, tree, branch))
                    self.finish(req, rid, tip, base, self.laid)
                finally:
                    self.leave()
            self.enter(home, rid)
            try:
                self.build_package(rid, req, result, tree, tip, base)
            finally:
                self.leave()
        finally:
            if probe:
                self.remove_directory(home)
                result.setdefault('notes', []).append('the probe\'s directory %s removed after the request' % home)

    def build_package(self, rid, req, result, tree, tip, base):
        """The package's composition laid in the directory under the build path, built, handed over, run."""
        branch = req['branch']
        runs = req['runs']
        bdir = os.path.join(self.home, 'build', req['preset'])
        self.lay(tree, tip)
        targets = self.request_targets(req)
        ctests = {}
        if any(r['kind'] == 'ctest' for r in runs):
            # what each entry's command names is built by the request's build
            ctests = self.ctest_entries(req, bdir, [r['name'] for r in runs if r['kind'] == 'ctest'])
            for run in runs:
                if run['kind'] == 'ctest' and run['name'] in ctests:
                    built = self.ctest_targets(bdir, ctests[run['name']])
                    ctests[run['name']]['built'] = built
                    targets += [t for t in built if t not in targets]
        # with no target the build step configures and builds nothing: a build without a target would build every
        # one (the runs that need none: rules_lint and include_cleaner, which read the configure; a fuzz harness,
        # which run.sh builds in its own directory; a ctest entry that names nothing to build)
        configure_only = not targets
        # the checks that read no build of the library run before the build: a rules-lint finding of the tip's
        # plugin in a library unit stops the build, and their answers stand all the same
        early = [r for r in runs if r['kind'] == 'check' and not CHECKS[r['check']]['targets']]
        if early:
            how, code = self.configure(self.tree, req['preset'], bdir, self.log_path('configure for the checks'))
            if code == 0:
                for run in early:
                    result['steps'].append(self.run_check(req, bdir, run, result))
            else:
                early = []   # the build step's configure fails again and says why; the checks are listed not run
        step = self.build(req, bdir, targets, 'build', configure_only=configure_only)
        result['steps'].append(step)
        if not step['ok']:
            self.not_run(result, step, [r for r in runs if r not in early and r['kind'] not in ('old_code',
                                                                                              'compile_time')])
            result['reason'] = 'the build of %s\'s composition failed' % branch
            return self.finish(req, rid, tip, base, tree)
        if (req.get('piece') or {}).get('last'):
            # the last piece of a request for all: after every configuration, nothing of all is left to build
            # (DESIGN 1525 point 3), decided by ninja's dry run of the whole target without the regeneration
            left = edges_left_of_all(bdir)
            result['steps'].append({
                'name': 'nothing of %s left' % ALL_TARGET, 'kind': 'complete', 'ok': left == 0, 'exit': 0 if left == 0
                else 1, 'seconds': 0.0, 'timed_out': False, 'log': None, 'edges_left': left,
                'failing': [] if left == 0 else ['a dry run of %s after its configurations plans %s edge(s): the '
                                                 'configurations read from the graph missed them' % (
                                                     ALL_TARGET, 'unknown' if left is None else left)]})
        for prog in req.get('hand', []):
            self.hand(result, bdir, prog, prog)
        for run in runs:
            if run['kind'] == 'measure':
                self.hand(result, bdir, run['program'], 'B_' + run['program'])
            elif run['kind'] == 'old_code':
                self.hand(result, bdir, run['program'], 'new_' + run['program'])
        for i, run in enumerate(runs):
            kind = run['kind']
            if kind in ('old_code', 'compile_time') or (kind == 'measure' and not run.get('cases')) or run in early:
                continue
            if kind == 'ctest':
                result['steps'].extend(self.run_ctest(req, bdir, run, ctests[run['name']]))
                continue
            if kind in ('fuzz', 'measure', 'probe'):
                step = getattr(self, 'run_' + kind)(rid, req, bdir, run, i, result)
            elif kind == 'check':
                step = self.run_check(req, bdir, run, result)
            else:
                step = getattr(self, 'run_' + kind)(rid, req, bdir, run, i)
            result['steps'].append(step)
        self.finish(req, rid, tip, base, tree)

    def finish(self, req, rid, tip, base, tree):
        """What the directory holds after the request, for the listing."""
        count = read_state(self.home).get('requests', 0)
        self.save_state(package=req['branch'], tip=tip, base=base, composition=tree, last_request=time.time(),
                        last_id=rid, requests=count + 1, review_probe=bool(req.get('review_probe')))

    def old_code_files(self, run, files, tip):
        """The files of the old code: the package's test files (under tests/, or those the run names, each one of
        the request's), over the files of the revision the run names (a fix round's previous commit), if any."""
        tests = run.get('files') or sorted(p for p in files if p.startswith('tests/'))
        if not tests:
            raise Refused('old_code: the request carries no file under tests/ and names none')
        strange = [p for p in tests if p not in files]
        if strange:
            raise Refused('old_code: %s is no file the request carries' % ', '.join(strange))
        old, about = {}, {'test_files': tests}
        if run.get('revision'):
            rbase, rfiles = self.revision_files(run['revision'], tip)
            rfiles = self.refuse_both_sides(rbase, tip, rfiles, 'the revision %s (base %s)' % (run['revision'][:12],
                                                                                       rbase[:12]))
            old.update(rfiles)
            about.update(revision=run['revision'], revision_base=rbase, revision_files=len(rfiles))
        for p in tests:
            old[p] = files[p]
        return old, about

    def not_run(self, result, step, runs):
        """A failed build: the runs that came after it, named, and a rules-lint finding of the tip's plugin that
        stopped it named as one."""
        lint = step.get('rules_lint_findings') or []
        if lint:
            result.setdefault('notes', []).append(
                'the build stopped on a rules-lint finding of the tip\'s plugin (every build of the seat loads it): '
                + ' | '.join(lint[:5]))
        names = []
        for r in runs:
            names.append('check %s' % r['check'] if r['kind'] == 'check' else
                         'ctest %s' % r['name'] if r['kind'] == 'ctest' else
                         '%s %s' % (r['kind'], r.get('program') or r.get('harness') or r.get('name') or ''))
        if names:
            result['not_run'] = [n.strip() for n in names]
            result.setdefault('notes', []).append('not run, since the build failed: %s' % ', '.join(result['not_run']))

    def plugin(self, tip):
        """The rules lint plugin built from the tip's tools/rules_lint (DESIGN 1303 round 2): every build loads it,
        so a package changing the lint changes no unit's command line. None when the tip has no
        tools/rules_lint/build.sh. Built once per content of that directory, by its own build.sh, which keeps it
        under $TMPDIR by the hash of its sources: the same path the tree's own configure would give."""
        ident = git(self.repo, 'rev-parse', '--verify', '-q', tip + ':tools/rules_lint', check=False).strip()
        if not ident or git(self.repo, 'cat-file', '-t', tip + ':tools/rules_lint/build.sh',
                            check=False).strip() != 'blob':
            return None
        known = getattr(self, 'plugins', {})
        if ident in known and os.path.exists(known[ident]['path']):
            return dict(known[ident], tip=tip)
        src = os.path.join(self.builds, 'rules-lint-src', ident)
        if not os.path.isdir(os.path.join(src, 'tools', 'rules_lint')):
            os.makedirs(src, exist_ok=True)
            arch = subprocess.run(['git', '-C', self.repo, 'archive', tip, 'tools/rules_lint'], capture_output=True,
                                  env=git_env())
            if arch.returncode != 0:
                raise Refused('git archive of the tip\'s tools/rules_lint: %s' % arch.stderr.decode()[:300])
            subprocess.run(['tar', '-x', '-C', src], input=arch.stdout, check=True)
        r = subprocess.run(['sh', os.path.join(src, 'tools', 'rules_lint', 'build.sh'), '--plugin'],
                           capture_output=True, text=True)
        if r.returncode != 0 or not r.stdout.strip():
            raise Refused('the rules lint plugin of the tip %s did not build: %s' % (tip[:12], (r.stderr or
                                                                                              r.stdout)[-500:]))
        known[ident] = {'path': r.stdout.strip().splitlines()[-1], 'source': ident}
        self.plugins = known
        return dict(known[ident], tip=tip)

    def log_path(self, name):
        self.step_no += 1
        return os.path.join(self.logdir, '%02d-%s.log' % (self.step_no, re.sub(r'[^A-Za-z0-9._-]+', '_', name)))

    # --- building ----------------------------------------------------------------------------------------------

    def preset_digest(self, tree, preset):
        """The digest of the preset's definition in the copy: the preset and every preset it inherits, from
        CMakePresets.json and CMakeUserPresets.json, with the toolchain files they name."""
        presets = {}
        for fname in ('CMakePresets.json', 'CMakeUserPresets.json'):
            p = os.path.join(tree, fname)
            if os.path.exists(p):
                try:
                    with open(p) as f:
                        items = json.load(f).get('configurePresets', [])
                    for item in items:
                        presets[item['name']] = item
                except (ValueError, AttributeError, TypeError, KeyError) as e:
                    raise Refused('%s of the tree does not read as presets: %s: %s' % (fname, type(e).__name__, e))
        if preset not in presets:
            raise Refused('the composition has no configure preset %r' % preset)
        chain, todo = [], [preset]
        while todo:
            name = todo.pop(0)
            if name in presets and presets[name] not in chain:
                chain.append(presets[name])
                inh = presets[name].get('inherits', [])
                todo += [inh] if isinstance(inh, str) else inh
        h = hashlib.sha256(json.dumps(chain, sort_keys=True).encode())
        for item in chain:
            tc = item.get('toolchainFile')
            if tc:
                tp = os.path.join(tree, tc.replace('${sourceDir}/', ''))
                if os.path.exists(tp):
                    with open(tp, 'rb') as f:
                        h.update(f.read())
        return h.hexdigest(), chain

    def files_digest(self, tree, extra=()):
        names = git(tree, 'ls-files').splitlines() + sorted(extra)
        return hashlib.sha256('\n'.join(names).encode()).hexdigest()

    def cmake_digest(self, tree):
        """The digest of the build files of the copy (every tracked CMakeLists.txt and *.cmake, by blob): when it
        changes, the seat configures itself, where ninja would re-run CMake inside the build."""
        rows = [l for l in git(tree, 'ls-files', '-s').splitlines()
                if l.endswith(('/CMakeLists.txt', '\tCMakeLists.txt', '.cmake', '.cmake.in'))]
        return hashlib.sha256('\n'.join(rows).encode()).hexdigest()

    def configure(self, tree, preset, bdir, log, extra_files=()):
        """Configures bdir only when needed; returns (what was done, exit code)."""
        state_path = os.path.join(bdir, '.build-seat.json')
        state = {}
        if os.path.exists(state_path):
            with open(state_path) as f:
                state = json.load(f)
        pdig, _ = self.preset_digest(tree, preset)
        fdig = self.files_digest(tree, extra_files)
        cdig = self.cmake_digest(tree)
        plug = self.cur_plugin['path'] if getattr(self, 'cur_plugin', None) else ''
        fresh = os.path.exists(os.path.join(bdir, 'CMakeCache.txt'))
        if not fresh:
            how = 'configured (new build directory)'
        elif state.get('preset') != preset or state.get('preset_digest') != pdig:
            how = 'configured --fresh (the preset changed)'
        elif state.get('files_digest') != fdig:
            how = 're-configured (the set of tracked files changed)'
            fresh = False
        elif state.get('cmake_digest') != cdig:
            how = 're-configured (the build files changed)'
            fresh = False
        elif state.get('plugin', '') != plug:
            how = 're-configured (the tip\'s rules lint plugin changed)'
            fresh = False
        else:
            # configured earlier in this request (to read its ctest entries, for the checks): said so, not 'kept'
            return self.configured.get(bdir, 'kept'), 0
        # the helper lists (tests/helpers/<program>.txt, file(GENERATE)) are written again by this configure; one
        # the build files of this composition no longer write must not stand in for a list (the review's D7)
        shutil.rmtree(os.path.join(bdir, 'tests', 'helpers'), ignore_errors=True)
        os.makedirs(bdir, exist_ok=True)
        launcher = ';'.join([sys.executable, '-I', self.meter])
        cmd = ['cmake', '-S', tree, '--preset', preset, '-B', bdir]
        if how.startswith('configured --fresh'):
            cmd.append('--fresh')
        if how.startswith('re-'):
            cmd = ['cmake', '-S', tree, '-B', bdir]
        else:
            cmd += ['-DCMAKE_C_COMPILER_LAUNCHER=%s;compile' % launcher,
                    '-DCMAKE_CXX_COMPILER_LAUNCHER=%s;compile' % launcher,
                    '-DCMAKE_CXX_LINKER_LAUNCHER=%s;link' % launcher,
                    '-DCMAKE_C_LINKER_LAUNCHER=%s;link' % launcher,
                    # the test programs refuse to run outside the build path without the hand-over's variables
                    # (tests/seat_guard.h, DESIGN 1343 fix 4)
                    '-DSGCL_TEST_SEAT_GUARD=ON']
        if plug:
            cmd.append('-DSGCL_RULES_LINT_PLUGIN_PATH=' + plug)
        code, _, _, _ = run_capped(cmd, log, 1800, cwd=tree)
        if code == 0:
            write_whole(state_path, {'preset': preset, 'preset_digest': pdig, 'files_digest': fdig,
                                     'cmake_digest': cdig, 'plugin': plug})
            self.configured[bdir] = how + ', earlier in this request'
        return how, code

    def build(self, req, bdir, targets, name, configure_only=False, interrupt=None, keep_going=False):
        tree, extra_files = self.tree, ()
        log = self.log_path(name)
        step = {'name': name, 'kind': 'build', 'targets': targets, 'log': log, 'load_start': load(),
                'tree': tree, 'build_dir': bdir, 'composition': self.laid, 'timed_out': False}
        how, code = self.configure(tree, req['preset'], bdir, log, extra_files)
        step['configure'] = how
        if code != 0:
            with open(log, errors='replace') as f:
                text = f.read()
            step.update(ok=False, exit=code, seconds=0.0,
                        failing=failing_lines(text, r'CMake Error|error:') or text.splitlines()[-20:])
            return step
        if configure_only:
            step.update(ok=True, exit=0, seconds=0.0, units=0, compile_user=0.0, compile_sys=0.0, links=0,
                        link_user=0.0, link_sys=0.0, total_user=None, total_sys=None, units_by_dir={},
                        load_end=load(), failing=[], configure_only=True)
            return step
        meter_log = log[:-4] + '.meter'
        open(meter_log, 'w').close()
        env = dict(os.environ)
        env[METER_ENV] = meter_log
        cmd = self.wrapper + ['cmake', '--build', bdir, '-j', str(self.jobs(req)), '--target'] + targets
        if keep_going:
            cmd += ['--', '-k', '0']   # ninja builds every edge a failure does not reach (the base's follow)
        code, seconds, timed_out, ru = run_capped(cmd, log, req.get('build_cap', BUILD_CAP), cwd=tree, env=env,
                                                  interrupt=interrupt)
        interrupted = timed_out and interrupt is not None and not STOP and interrupt()
        units = links = 0
        cu = cs = lu = ls = 0.0
        objects = []
        with open(meter_log) as f:
            for line in f:
                try:
                    m = json.loads(line)
                except ValueError:
                    continue
                if m['kind'] == 'compile':
                    units += 1
                    cu += m['user']
                    cs += m['sys']
                    objects.append(m['out'])
                else:
                    links += 1
                    lu += m['user']
                    ls += m['sys']
        with open(log, errors='replace') as f:
            text = f.read()
        step.update(ok=code == 0 and not timed_out, exit=code, seconds=seconds, timed_out=timed_out,
                    units=units, compile_user=round(cu, 1), compile_sys=round(cs, 1), links=links,
                    link_user=round(lu, 1), link_sys=round(ls, 1),
                    total_user=round(ru.ru_utime, 1) if ru else None, total_sys=round(ru.ru_stime, 1) if ru else None,
                    units_by_dir=units_by_dir(objects), load_end=load(), meter=meter_log,
                    failing=[] if code == 0 else failing_lines(text, r'error:|^FAILED:|TIMEOUT|ninja: build stopped'),
                    rules_lint_findings=[] if code == 0 else failing_lines(text, r'error: rules-lint [A-Z]'))
        if interrupted:
            step['interrupted'] = True
        return step

    def find_program(self, bdir, program):
        for root, dirs, files in os.walk(bdir):
            dirs[:] = [d for d in dirs if d != 'CMakeFiles' and not d.endswith('.dir')]
            if program in files:
                p = os.path.join(root, program)
                if os.access(p, os.X_OK):
                    return p
        raise Refused('no program %r in %s' % (program, bdir))

    # --- the runs ----------------------------------------------------------------------------------------------

    def cap(self, run, default=None):
        return run.get('cap', default if default is not None else DEFAULT_CAPS[run['kind']])

    def step_from(self, name, kind, log, code, seconds, timed_out, patterns, after=0, ok=None):
        with open(log, errors='replace') as f:
            text = f.read()
        if ok is None:
            ok = code == 0 and not timed_out
        failing = [] if ok else failing_lines(text, patterns + '|build_seat: TIMEOUT', after)
        if not ok and not failing:
            failing = text.splitlines()[-20:]
        return {'name': name, 'kind': kind, 'ok': ok, 'exit': code, 'seconds': seconds, 'timed_out': timed_out,
                'log': log, 'failing': failing}, text

    def run_test(self, rid, req, bdir, run, i):
        name = 'test %s' % run['program']
        log = self.log_path(name)
        prog = self.find_program(bdir, run['program'])
        cmd = [prog, '--gtest_brief=1'] + (['--gtest_filter=' + run['filter']] if run.get('filter') else [])
        code, seconds, timed_out, _ = run_capped(cmd + run.get('args', []), log, self.cap(run), cwd=self.tree)
        step, _ = self.step_from(name, 'test', log, code, seconds, timed_out,
                                 r'^\[  FAILED  \]|: Failure$', after=3)
        step['filter'] = run.get('filter')
        return step

    def run_fuzz(self, rid, req, bdir, run, i, result):
        """The harness built by tests/fuzz/run.sh's own build step in the seat's tree (SGCL_FUZZ_BUILD_ONLY=1:
        the fuzz library in build-fuzz/lib, the harness, its link), metered, and handed over under its name; the
        requester runs it (SGCL_FUZZ_BINARY=<it> sh tests/fuzz/run.sh <harness> <seconds>)."""
        name = 'fuzz build %s' % os.path.basename(run['harness'])
        log = self.log_path(name)
        env = dict(os.environ, SGCL_FUZZ_BUILD_JOBS=str(self.jobs(req)), SGCL_FUZZ_BUILD_ONLY='1',
                   SGCL_BUILD_WRAPPER=' '.join(shlex.quote(w) for w in self.wrapper))
        # run.sh reads the libraries an oracle needs from the harness's includes (tests/fuzz/libs.sh): the runner's
        # own environment adds none
        env.pop('SGCL_FUZZ_LIBS', None)
        # the compiles of the fuzz library's build go through the meter: CMake takes the launcher from the
        # environment when it configures build-fuzz/lib for the first time (the harness's two compiles by run.sh
        # itself are not metered)
        meter_log = log[:-4] + '.meter'
        open(meter_log, 'w').close()
        launcher = ';'.join([sys.executable, '-I', self.meter])
        env.update({METER_ENV: meter_log, 'CMAKE_CXX_COMPILER_LAUNCHER': launcher + ';compile',
                    'CMAKE_C_COMPILER_LAUNCHER': launcher + ';compile'})
        code, seconds, timed_out, _ = run_capped(['sh', 'tests/fuzz/run.sh', run['harness'], '0'], log,
                                                 self.cap(run), cwd=self.tree, env=env)
        step, _ = self.step_from(name, 'fuzz', log, code, seconds, timed_out, r'run\.sh:|error:')
        step.update(read_meter(meter_log))
        if step['ok']:
            prog = re.sub(r'_fuzz$', '', os.path.splitext(os.path.basename(run['harness']))[0])
            built = os.path.join(self.tree, 'build-fuzz', 'bin', prog)
            step['program'] = self.hand_file(result, built, prog + '_fuzz')
            step['run_with'] = 'SGCL_FUZZ_BINARY=%s sh tests/fuzz/run.sh %s <seconds>' % (step['program'],
                                                                                         run['harness'])
        return step

    def run_pages(self, rid, req, bdir, run, i):
        log = self.log_path('pages')
        env = dict(os.environ, SGCL_BUILD_WRAPPER=' '.join(shlex.quote(w) for w in self.wrapper))
        cmd = [sys.executable, '-I', 'tools/run_blocks.py'] + run['pages'] + ['--strict', '--build', bdir,
                                                                             '-j', str(self.jobs(req))]
        code, seconds, timed_out, _ = run_capped(cmd, log, self.cap(run), cwd=self.tree, env=env)
        step, _ = self.step_from('pages', 'pages', log, code, seconds, timed_out,
                                 r'DIFFERS|BAD|UNCHECKED|error:|bad [1-9]|Traceback')
        step['pages'] = run['pages']
        return step

    def run_probe(self, rid, req, bdir, run, i, result):
        """One source compiled with the build directory's compiler and flags and linked with its library, handed
        over: the requester runs it."""
        pname = run.get('name', 'probe')
        name = 'probe %s' % pname
        log = self.log_path(name)
        src = os.path.join(self.logdir, 'probe-%d-%s.cpp' % (i, pname))
        with open(src, 'w') as f:
            f.write(run['source'])
        cache = read_cache(bdir)
        btype = cache.get('CMAKE_BUILD_TYPE', '').upper()
        flags = shlex.split(cache.get('CMAKE_CXX_FLAGS', '')) + shlex.split(cache.get('CMAKE_CXX_FLAGS_' + btype, ''))
        exe = os.path.join(self.logdir, 'probe-%d-%s' % (i, pname))
        libs = [os.path.join(bdir, 'lib%s.a' % t) for t in ('sgcl_tables', 'sgcl')]
        libs = [l for l in libs if os.path.exists(l)]
        cmd = [cache.get('CMAKE_CXX_COMPILER', 'c++'), '-std=c++20'] + flags + ['-I' + self.tree] \
            + run.get('flags', []) + [src, '-o', exe] + libs + SYSTEM_LIBRARIES
        code, seconds, timed_out, _ = run_capped(cmd, log, self.cap(run), cwd=self.tree)
        step, _ = self.step_from(name, 'probe', log, code, seconds, timed_out, r'error:')
        if step['ok']:
            step['program'] = self.hand_file(result, exe, pname)
        return step

    # --- the gate's checks, run by the seat --------------------------------------------------------------------

    def library_objects(self, bdir):
        """The objects of the library target sgcl in this composition: the inputs of its archive in ninja's graph
        that exist (a source another composition added leaves its object in CMakeFiles/sgcl.dir, which this list
        leaves out). Without build.ninja: every object under CMakeFiles/sgcl.dir, as the tool itself reads a build
        directory. (objects, how they were found)"""
        if os.path.exists(os.path.join(bdir, 'build.ninja')):
            r = subprocess.run(['ninja', '-C', bdir, '-t', 'inputs', 'sgcl'], capture_output=True, text=True)
            if r.returncode == 0:
                objs = []
                for line in r.stdout.split('\n'):
                    rel = os.path.normpath(line.strip())
                    if rel.startswith('CMakeFiles/sgcl.dir/') and rel.endswith('.o') and \
                            os.path.exists(os.path.join(bdir, rel)):
                        objs.append(os.path.join(bdir, rel))
                return sorted(set(objs)), 'the inputs of sgcl in ninja\'s graph'
        objs = []
        for d, _, files in os.walk(os.path.join(bdir, 'CMakeFiles', 'sgcl.dir')):
            objs += [os.path.join(d, f) for f in files if f.endswith('.o')]
        return sorted(objs), 'every object under CMakeFiles/sgcl.dir (no build.ninja)'

    def run_check(self, req, bdir, run, result):
        """One of the merge gate's checks that read a build directory, run with the composition's own script in
        the preset's copy, its full output in the hand-over directory (DESIGN 1311). The base is the tip: the copy's
        files and index are the composition, so `git diff <tip>` there is the package's files."""
        which = run['check']
        spec = CHECKS[which]
        tip = result['composition']['tip']
        ho = self.ho(result)
        out = os.path.join(ho['dir'], 'check-%s.txt' % which)
        jobs = str(self.jobs(req))
        script = spec['script']
        # -u: the tools print their findings on stdout and their summary line on stderr, both into one file; a
        # buffered stdout flushed in blocks would put the summary in the middle of a finding's line
        py = [sys.executable, '-u'] + (['-I'] if spec['isolated'] else [])
        if which in AUTHOR_CHECKS:
            return self.run_author_check(req, bdir, run, result, out, py)
        extra = {}
        if which == 'rules_lint':
            # the gate's form (merge_pkg.sh, check_rules_lint; DESIGN 1525 point 8): the whole tree of the
            # composition with a memo of the seat's own, so that what the gate refuses (a new finding against the
            # baseline, a mark with no finding on its line, which a run of --changed never checks, and the findings
            # that depend on other units) the check refuses too; one build path keeps the memo's keys across packages
            memo = os.path.join(self.builds, 'memo', 'rules_lint')
            os.makedirs(memo, exist_ok=True)
            rows = os.path.join(ho['dir'], 'check-rules_lint.json')
            extra = {'form': 'the whole tree, with the seat\'s memo', 'memo': memo, 'lint_rows': rows}
            cmd = py + [script, '-j', jobs, '--memo', memo, '--memo-verify', str(RULES_LINT_MEMO_VERIFY),
                        '--json', rows]
        elif which == 'include_cleaner':
            cmd = py + [script, '--check', '--changed', tip, '--build', bdir, '-j', jobs]
        else:
            objs, how = self.library_objects(bdir)
            listing = os.path.join(ho['dir'], 'check-%s.objects' % which)
            with open(listing, 'w') as f:
                f.write(''.join(o + '\n' for o in objs))
            extra = {'objects_from': how, 'objects_list': listing}
            cmd = py + [script, '-j', jobs] + (objs or [os.path.join(bdir, 'CMakeFiles', 'sgcl.dir')])
        # the script as the composition holds it: the copy's index (its HEAD is the tip)
        blob = git(self.tree, 'rev-parse', '--verify', '-q', ':' + script, check=False).strip()
        if not blob:
            with open(out, 'w') as f:
                f.write('build_seat: the composition has no %s\n' % script)
            return {'name': 'check %s' % which, 'kind': 'check', 'check': which, 'ok': False, 'exit': None,
                    'seconds': 0.0, 'timed_out': False, 'log': out, 'output': out, 'base': tip,
                    'failing': ['the composition has no %s' % script]}
        code, seconds, timed_out, ru = run_capped(cmd, out, self.cap(run), cwd=self.tree)
        with open(out, errors='replace') as f:
            text = f.read()
        step = {'name': 'check %s' % which, 'kind': 'check', 'check': which, 'exit': code, 'seconds': seconds,
                'timed_out': timed_out, 'log': out, 'output': out, 'base': tip, 'tool': script, 'tool_blob': blob,
                'cpu_user': round(ru.ru_utime, 1) if ru else None, 'cpu_sys': round(ru.ru_stime, 1) if ru else None,
                # the driver's own peak (getrusage of the process the seat waited for; bytes on macOS, KB on Linux)
                'maxrss': ru.ru_maxrss if ru else None}
        step.update(extra)
        step.update(parse_check(which, text))
        if which == 'rules_lint':
            step.update(lint_refusals(text, extra['lint_rows'], self.changed_since(tip)[0]))
        skipped = which == 'include_cleaner' and code == 77
        step['ok'] = (code == 0 or skipped) and not timed_out
        if skipped:
            step['skipped'] = 'no clang-include-cleaner on this machine (status 77): the gate takes it as a note'
        step['failing'] = [] if step['ok'] else (failing_lines(text, CHECK_FAILING[which], 1) or
                                                 text.splitlines()[-20:])
        if not step['ok'] and step.get('refused'):
            # what the gate refuses first, the package's files before the rest of the tree
            step['failing'] = ['%s:%s: %s%s%s' % (r['file'], r['line'], 'rules-lint %s [NEW] ' % r['code']
                                                  if r['kind'] == 'new' else '', r['text'],
                                                  '' if r['in_change'] else ' (a file the package does not change)')
                               for r in step['refused']] + [l for l in step['failing'] if '[NEW]' not in l and
                                                            ': a rules-lint mark ' not in l]
            step['failing'] = step['failing'][:FAILING_MAX]
        return step

    # --- the author's checks that start a compiler over the headers (DESIGN 1468) -------------------------------

    def run_author_check(self, req, bdir, run, result, out, py):
        """One of the four checks an author runs before READY that start a compiler over the tree's headers and read
        no build: layout_asserts, gcc_check, header_budget, inline_audit (DESIGN 1468). Each runs in the package's
        directory under the build path, after the configure, with the composition's own script, tables and baseline,
        under the build wrapper, its full output in the hand-over directory. The tools' verdicts are their own; a run
        that gives none (the tool or the compiler missing, a status the tool does not give for a verdict, its summary
        line missing, the cap) is not passed, its reason in "no_verdict" and "verdict"."""
        which = run['check']
        script = CHECKS[which]['script']
        tip = result['composition']['tip']
        step = {'name': 'check %s' % which, 'kind': 'check', 'check': which, 'ok': False, 'exit': None,
                'seconds': 0.0, 'timed_out': False, 'log': out, 'output': out, 'base': tip, 'tool': script,
                'reads': CHECKS[which]['reads'], 'read': None, 'nothing_to_read': False, 'counts': {},
                'summary': None, 'selection': [], 'cpu_user': 0.0, 'cpu_sys': 0.0, 'failing': []}
        open(out, 'w').close()
        blob = git(self.tree, 'rev-parse', '--verify', '-q', ':' + script, check=False).strip()
        if not blob:
            with open(out, 'w') as f:
                f.write('build_seat: the composition has no %s\n' % script)
            return self.no_verdict(step, 'the composition has no %s' % script)
        step['tool_blob'] = blob
        changed, removed = self.changed_since(tip)
        ctx = {'req': req, 'bdir': bdir, 'result': result, 'out': out, 'py': py, 'script': script,
               'jobs': str(self.jobs(req)), 'cap': self.cap(run), 'changed': changed, 'removed': removed,
               'ho': self.ho(result)['dir']}
        getattr(self, 'check_' + which)(step, ctx)
        if step['timed_out'] and not step.get('no_verdict'):
            self.no_verdict(step, 'the run reached its cap of %s s' % ctx['cap'])
        step['cpu_user'] = round(step['cpu_user'], 1)
        step['cpu_sys'] = round(step['cpu_sys'], 1)
        step['seconds'] = round(step['seconds'], 1)
        step['selection'] = step['selection'][:40]
        return step

    def no_verdict(self, step, why):
        """A check whose tool gave no verdict: not passed, never taken for 0 findings."""
        step['ok'] = False
        step['no_verdict'] = why
        step['verdict'] = 'no verdict: %s; the check is not passed' % why
        if why not in step['failing']:
            step['failing'] = [why] + step['failing']
        return step

    def changed_since(self, tip):
        """(the paths the composition changes against the tip and still holds, those it removes): `git diff <tip>` in
        the directory's tree, whose files are the composition."""
        def names(*extra):
            return [p for p in git(self.tree, 'diff', '--name-only', '-z', '--no-renames', *extra, tip).split('\0')
                    if p]
        return names('--diff-filter=d'), names('--diff-filter=D')

    def check_tool(self, step, ctx, cmd, deadline=None, log=None):
        """One run of a check's tool, under the build wrapper (a build slot), in the directory's tree: its output
        appended to the check's (or to log), its seconds and CPU added to the step's. Returns (exit, its output)."""
        log = log or ctx['out']
        start = os.path.getsize(log) if os.path.exists(log) else 0
        cap = ctx['cap'] if deadline is None else max(1, int(deadline - time.monotonic()))
        code, seconds, timed_out, ru = run_capped(self.wrapper + cmd, log, cap, cwd=self.tree)
        step['seconds'] += seconds
        if ru:
            step['cpu_user'] += ru.ru_utime
            step['cpu_sys'] += ru.ru_stime
        step['timed_out'] = step['timed_out'] or timed_out
        with open(log, 'rb') as f:
            f.seek(start)
            return code, f.read().decode(errors='replace')

    def ctest_compiler(self, step, ctx, which):
        """The compiler (and flags) the composition's ctest entry of the tool names: the tree's own rule for that tool
        in this configuration (layout_asserts_check: the build's compiler and SGCL_TOOL_CXX_FLAGS; header_budget:
        Apple's clang on Apple, the build's elsewhere). None, the step answered with no verdict, without the entry."""
        name = CHECK_CTEST[which]
        entry = ctest_commands(ctx['bdir']).get(name)
        cxx = option_value(entry or [], '--cxx')
        if not cxx:
            self.no_verdict(step, 'the build files of %s register no ctest %s naming --cxx, whose compiler the check '
                                  'takes' % (ctx['req']['preset'], name))
            return None, None
        step['compiler'] = cxx
        step['compiler_from'] = 'ctest %s' % name
        return cxx, option_value(entry, '--cxx-flags')

    def check_layout_asserts(self, step, ctx):
        """tools/layout_asserts.py <tree> --check with the compiler and flags of the ctest layout_asserts_check, over
        every module's table, whatever the change. Out of date: the asserts regenerated by the same script in a
        clone of sgcl/ and its tables beside the directory, handed over as a patch the author lays in its own
        worktree (git apply); nothing is written into the directory's tree or any worktree."""
        cxx, flags = self.ctest_compiler(step, ctx, 'layout_asserts')
        if cxx is None:
            return
        step['compiler_flags'] = flags or ''
        code, text = self.check_tool(step, ctx, ctx['py'] + [ctx['script'], self.tree, '--check', '--cxx', cxx,
                                                            '--cxx-flags=' + (flags or '')])
        step['exit'] = code
        step.update(parse_check('layout_asserts', text))
        stale = step.get('stale', [])
        if step['timed_out']:
            return
        if step['summary'] is None or code not in (0, 1) or (code == 1) != bool(stale) or \
                step['counts'].get('out_of_date') != len(stale):
            tail = [l for l in text.splitlines() if l.strip() and not l.startswith('$ ')][-12:]
            step['failing'] = tail
            return self.no_verdict(step, 'layout_asserts exited %s %s' % (
                code, 'without its summary line' if step['summary'] is None else
                'with %s out of date in its summary and %d headers named' % (step['counts'].get('out_of_date'),
                                                                               len(stale))))
        step['ok'] = code == 0
        if not step['ok']:
            step['failing'] = failing_lines(text, CHECK_FAILING['layout_asserts'], 0)
            self.layout_patch(step, ctx, cxx, flags or '', stale)

    def layout_patch(self, step, ctx, cxx, flags, stale):
        """The asserts of the stale headers regenerated by the composition's script in a clone of the tree's sgcl/,
        the script and tools/move_bodies.d (the probe reads nothing else), removed after: the difference handed
        over as check-layout_asserts.patch, paths from the root, for `git apply` in the author's worktree."""
        tmp = tempfile.mkdtemp(prefix='seat-layout-', dir=self.builds)
        log = os.path.join(ctx['ho'], 'check-layout_asserts.regenerated.txt')
        mode = self.copy_mode or 'copy'
        try:
            os.makedirs(os.path.join(tmp, 'tools'))
            copied = copy_tree(os.path.join(self.tree, 'sgcl'), os.path.join(tmp, 'sgcl'), mode) and \
                copy_tree(os.path.join(self.tree, ctx['script']), os.path.join(tmp, ctx['script']), mode) and \
                copy_tree(os.path.join(self.tree, 'tools', 'move_bodies.d'), os.path.join(tmp, 'tools',
                                                                                         'move_bodies.d'), mode)
            if not copied:
                step['patch_error'] = 'the copy of sgcl/ and the tables for the regeneration failed'
                return
            before = {'seconds': step['seconds'], 'cpu_user': step['cpu_user']}
            code, _ = self.check_tool(step, ctx, ctx['py'] + [os.path.join(tmp, ctx['script']), tmp, '--cxx', cxx,
                                                             '--cxx-flags=' + flags], log=log)
            step['patch_seconds'] = round(step['seconds'] - before['seconds'], 1)
            if code != 0:
                step['patch_error'] = 'the regeneration exited %s: %s' % (code, log)
                return
            lines = []
            for h in stale:
                with open(os.path.join(self.tree, h), errors='replace') as f:
                    old = f.read().splitlines(True)
                with open(os.path.join(tmp, h), errors='replace') as f:
                    new = f.read().splitlines(True)
                for line in difflib.unified_diff(old, new, 'a/' + h, 'b/' + h):
                    lines.append(line if line.endswith('\n') else line + '\n\\ No newline at end of file\n')
            patch = os.path.join(ctx['ho'], 'check-layout_asserts.patch')
            with open(patch, 'w') as f:
                f.write(''.join(lines))
            step['patch'] = patch
            step['patch_headers'] = list(stale)
            step['lay_with'] = 'git apply %s (in the worktree, then ask again)' % shlex.quote(patch)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def check_gcc_check(self, step, ctx):
        """tools/gcc_check.py over every public header of the tree, as the merge gate runs it, with the seat's memo
        (<builds>/memo/gcc_check, DESIGN 1341): a header whose unit's inputs a former run of any package already read
        is answered from it, the findings those of a run without it; the compiler is the tool's own (Homebrew's
        g++-16, $SGCL_GCC)."""
        memo = os.path.join(self.builds, 'memo', 'gcc_check')
        os.makedirs(memo, exist_ok=True)
        code, text = self.check_tool(step, ctx, ctx['py'] + [ctx['script'], '--root', self.tree, '-j', ctx['jobs'],
                                                            '--memo', memo])
        step['exit'] = code
        step['memo_dir'] = memo
        step.update(parse_check('gcc_check', text))
        if step['timed_out']:
            return
        new = step['counts'].get('new')
        units_failed = step['counts'].get('units_failed', 0)
        if step['summary'] is None or code not in (0, 1, 2) or (code == 1 and not new) or \
                (code == 2 and not units_failed):
            tail = [l for l in text.splitlines() if l.strip() and not l.startswith('$ ')][-12:]
            step['failing'] = tail
            return self.no_verdict(step, 'gcc_check exited %s %s' % (
                code, 'without its summary line' if step['summary'] is None else 'without a finding to give it'))
        step['ok'] = code == 0
        if not step['ok']:
            step['failing'] = failing_lines(text, CHECK_FAILING['gcc_check'], 0)

    def check_header_budget(self, step, ctx):
        """tools/header_budget.py --report over the headers the change reaches, with the compiler of the ctest
        header_budget: the headers under sgcl/ the package changes or removes, every header whose #include lines
        reach one of them, the headers of the table's rows the package changes; every header the table checks when
        it changes a line of the table that is no row, or the tool. The tool's own rules decide each row (its parse
        time the least CPU time of its runs, as DESIGN 1300 reads a build under load); nothing to read without such a
        change."""
        cxx, _ = self.ctest_compiler(step, ctx, 'header_budget')
        if cxx is None:
            return
        named, why, whole, rows = budget_selection(self.tree, ctx['result']['composition']['tip'], ctx['changed'],
                                                   ctx['removed'], ctx['script'])
        step['selection'] = why
        if not whole and not named:
            step.update(ok=True, read=0, nothing_to_read=True, summary='header_budget: the change touches no header '
                        'under sgcl/, no row of the table and not the tool: nothing to read')
            return
        step['headers_named'] = None if whole else named
        # the parallelism of the ctest entry, at which the table's milliseconds were measured: parses run beside
        # each other slow each other's CPU time, so the request's J would read rows over their budget (trial of
        # DESIGN 1468: four async rows 3 to 7 % over at -j 12, load 14 to 26); the request's J without the entry's
        jobs = option_value(ctest_commands(ctx['bdir']).get(CHECK_CTEST['header_budget']) or [], '-j') or ctx['jobs']
        step['jobs'] = jobs
        code, text = self.check_tool(step, ctx, ctx['py'] + [ctx['script'], '--root', self.tree, '--cxx', cxx, '-j',
                                                            jobs, '--report'] + ([] if whole else named))
        step['exit'] = code
        parsed = parse_check('header_budget', text)
        parsed['selection'] = why + parsed['selection']
        step.update(parsed)
        for r in step.get('rows', []):
            row = rows.get(r['header'])
            r['budget_lines'], r['budget_ms'] = (row[0], row[1]) if row else (None, None)
        if step['timed_out']:
            return
        if step['summary'] is None or code not in (0, 1) or (code == 1) != bool(step['counts'].get('failed')):
            tail = [l for l in text.splitlines() if l.strip() and not l.startswith('$ ')][-12:]
            step['failing'] = tail
            return self.no_verdict(step, 'header_budget exited %s %s' % (
                code, 'without its summary line' if step['summary'] is None else 'against its summary'))
        step['ok'] = code == 0
        if not step['ok']:
            step['failing'] = failing_lines(text, CHECK_FAILING['header_budget'], 0)

    def check_inline_audit(self, step, ctx):
        """tools/inline_audit.py over each header under sgcl/ the package changes, read as its own umbrella (a header
        under detail/ that clang does not read alone, through its module's umbrella), with the clang++ of the PATH,
        as the tool starts it. Its lists are handed over; the answer names the bodies of those headers that RULES
        section 5 asks a reason for (over 3 lines, neither a template nor constexpr; a coroutine that is no
        template), which the tool lists and does not judge (the header budget's inline rule does). A header clang
        does not read is a finding; a status the tool does not give is no verdict."""
        heads = sorted(p for p in ctx['changed'] if p.startswith('sgcl/') and p.endswith('.h'))
        step['compiler'] = shutil.which('clang++') or 'clang++'
        step['compiler_from'] = 'the PATH (the tool starts clang++)'
        if not heads:
            step.update(ok=True, read=0, nothing_to_read=True,
                        summary='inline_audit: the change holds no header under sgcl/: nothing to read')
            return
        lists = os.path.join(ctx['ho'], 'inline_audit')
        os.makedirs(lists, exist_ok=True)
        deadline = time.monotonic() + ctx['cap']
        done = {}           # umbrella -> exit status of its run (1 only with the tool's own line of clang's error)
        through = {}        # header -> the umbrella whose list holds it
        tried = {}          # header -> the umbrellas tried, in order
        unreached = {}      # header under detail/ -> its module's umbrella, which does not include it
        codes = {}          # umbrella -> the tool's exit status as it was
        for h in heads:
            tries = [h]
            umbrella = 'sgcl/%s.h' % h.split('/')[1] if h.count('/') >= 2 else None
            if 'detail' in h.split('/') and umbrella and os.path.isfile(os.path.join(self.tree, umbrella)):
                # the umbrella's list holds the header's bodies only where its include lines reach it (review of
                # round 0, M1: an umbrella that does not include it read 0 bodies of a header nobody saw)
                if umbrella in header_includers(self.tree, [h]):
                    tries.append(umbrella)
                else:
                    unreached[h] = umbrella
            tried[h] = []
            for u in tries:
                if u not in done:
                    tsv = os.path.join(lists, u.replace('/', '__') + '.tsv')
                    code, text = self.check_tool(step, ctx, ctx['py'] + [ctx['script'], self.tree, u, tsv], deadline)
                    # status 1 is clang's error only with the tool's own line; without it (no clang++ to start, a
                    # traceback) it is no list (review of round 0, M2)
                    codes[u] = code
                    done[u] = code if code != 1 or 'inline_audit: clang reports an error' in text else -1
                tried[h].append(u)
                if done[u] == 0:
                    through[h] = u
                    break
                if step['timed_out'] or done[u] != 1:
                    break
            if step['timed_out']:
                break
        # each header's last try decides: a detail header read through its umbrella is read, its own try's 1 aside
        step['exit'] = max(codes[t[-1]] for t in tried.values() if t) if codes else None
        step['umbrellas'] = through
        if step['timed_out']:
            return
        bodies, long_bodies, coros = 0, [], []
        for h, u in sorted(through.items()):
            for row in inline_rows(os.path.join(lists, u.replace('/', '__') + '.tsv'), self.tree):
                if row['header'] != h:
                    continue
                bodies += 1
                if row['lines'] > 3 and not row['template'] and not row['constexpr'] and not row['lambda']:
                    long_bodies.append(row)
                if row['coroutine'] and not row['template']:
                    coros.append(row)
        step['read'] = len(through)
        step['counts'] = {'bodies': bodies, 'long_bodies': len(long_bodies), 'coroutine_bodies': len(coros)}
        step['lists'] = lists
        step['selection'] = ['%s:%d: %s: a body of %d lines, neither a template nor constexpr' % (
            r['header'], r['first'], r['name'], r['lines']) for r in long_bodies] + \
            ['%s:%d: %s: a coroutine body that is no template' % (r['header'], r['first'], r['name']) for r in coros]
        step['summary'] = 'inline_audit: %d headers read, %d bodies, %d over 3 lines neither a template nor ' \
                          'constexpr, %d coroutine bodies no template' % (len(through), bodies, len(long_bodies),
                                                                           len(coros))
        odd = [h for h in heads if h not in through and any(done[u] != 1 for u in tried[h])]
        unread = [h for h in heads if h not in through and h not in odd]
        if odd:
            step['failing'] = ['%s: inline_audit exited %s' % (h, ', '.join(
                '%s through %s%s' % (codes[u], u, ' without its line of clang\'s error' if done[u] == -1 else '')
                for u in tried[h])) for h in odd]
            return self.no_verdict(step, 'inline_audit exited with a status that is no list of %s' %
                                   ', '.join(odd[:5]))
        step['ok'] = not unread
        if unread:
            step['failing'] = ['%s: clang reports an error reading it (%s)%s' % (
                h, ', '.join(tried[h]), '; %s does not include it' % unreached[h] if h in unreached else '')
                for h in unread]

    # --- the compile time of a header or a unit ----------------------------------------------------------------

    def run_compile_time(self, req, bdir, run, tip, tip_tree, tree, branch):
        """Each source compiled with -ftime-trace on the tip alone, then on the package's composition, twice on
        each, one after the other, in one series; the figures of the COMPILE: line (RULES section 10)."""
        log = self.log_path('compile time')
        start = time.monotonic()
        sides = (('before', tip_tree), ('after', tree))
        files = {s: {} for s in run['sources']}
        ok = True
        load_start = load()
        for side, at in sides:
            self.lay(at, tip)
            how, code = self.configure(self.tree, req['preset'], bdir, log)
            if code != 0:
                ok = False
                for s in run['sources']:
                    files[s][side] = {'error': 'the build directory did not configure on the tree %s' % at[:12]}
                continue
            cache = read_cache(bdir)
            commands = None
            for k, src in enumerate(run['sources']):
                if not os.path.isfile(os.path.join(self.tree, src)):
                    files[src][side] = {'absent': True}
                    continue
                obj = os.path.join(self.logdir, 'compile-%s-%d.o' % (side, k))
                if src.endswith(HEADER_SUFFIXES):
                    tu = os.path.join(self.logdir, 'compile-%s-%d.cpp' % (side, k))
                    with open(tu, 'w') as f:
                        f.write('#include <%s>\n' % src)
                    cmd, cwd = header_command(cache, self.tree, tu, obj), self.tree
                else:
                    if commands is None:
                        commands = compile_commands(bdir)
                    got = unit_command(commands, cache, self.tree, src, obj)
                    if got is None:
                        ok = False
                        files[src][side] = {'error': 'no compile command of %s in the build directory' % src}
                        continue
                    cmd, cwd = got
                runs = []
                for _ in range(2):
                    trace = obj[:-2] + '.json'
                    for p in (obj, trace):
                        if os.path.exists(p):
                            os.remove(p)
                    code, seconds, timed_out, ru = run_capped(cmd, log, self.cap(run), cwd=cwd)
                    one = {'exit': code, 'timed_out': timed_out, 'wall': seconds,
                           'user': round(ru.ru_utime, 3) if ru else None, 'sys': round(ru.ru_stime, 3) if ru else None}
                    one.update(read_trace(trace))
                    runs.append(one)
                    if code != 0 or timed_out:
                        ok = False
                good = [r for r in runs if r['exit'] == 0 and not r['timed_out'] and r['user'] is not None]
                entry = {'runs': runs}
                if good:
                    best = min(good, key=lambda r: r['user'] + r['sys'])
                    entry.update(cpu=round(best['user'] + best['sys'], 3), frontend=best.get('frontend'),
                                 backend=best.get('backend'))
                files[src][side] = entry
        for src, sides_of in files.items():
            sides_of['line'] = 'COMPILE: %s before %s after %s (build seat: the compiler\'s CPU, the least of two ' \
                               'compiles a side, one series; -ftime-trace\'s frontend and backend; the tip ' \
                               '%s alone, then with the files of %s (tree %s); load %s to %s)' % (
                                   src, compile_figure(sides_of.get('before', {})),
                                   compile_figure(sides_of.get('after', {})), tip[:12], branch, tree[:12],
                                   load_start, load())
        with open(log, errors='replace') as f:
            text = f.read()
        return {'name': 'compile time', 'kind': 'compile_time', 'ok': ok, 'exit': 0 if ok else 1,
                'seconds': round(time.monotonic() - start, 2), 'timed_out': False, 'log': log,
                'compositions': {'before': tip, 'after': tree}, 'sources': files,
                'failing': [] if ok else (failing_lines(text, r'error:|TIMEOUT') or text.splitlines()[-20:])}

    # --- a ctest entry -----------------------------------------------------------------------------------------

    def ctest_entries(self, req, bdir, names):
        """The ctest entries of the composition's build files ({name: entry} of ctest --show-only=json-v1), after
        the configure; a name it does not register refuses the request."""
        log = self.log_path('configure for ctest')
        how, code = self.configure(self.tree, req['preset'], bdir, log)
        if code != 0:
            return {}   # the build step's own configure fails again and says why
        r = subprocess.run(['ctest', '--test-dir', bdir, '--show-only=json-v1'], capture_output=True, text=True,
                           cwd=bdir)
        if r.returncode != 0:
            raise Refused('ctest --show-only=json-v1 in %s: %s' % (bdir, (r.stderr or r.stdout).strip()[:300]))
        try:
            entries = {t['name']: t for t in json.loads(r.stdout).get('tests', [])}
        except (ValueError, KeyError, TypeError, AttributeError) as e:
            raise Refused('ctest --show-only=json-v1 in %s does not read: %s' % (bdir, e))
        unknown = [n for n in names if n not in entries]
        if unknown:
            raise Refused('ctest: %s is no entry the composition\'s build files register (%d entries; ctest '
                          '--test-dir <build> -N lists them)' % (', '.join(unknown), len(entries)))
        # the command as the build files wrote it: ctest's JSON leaves out the command of an entry whose program
        # is not built yet, the case this kind exists for
        commands = ctest_commands(bdir)
        for n in names:
            entries[n] = dict(entries[n], command=commands.get(n) or entries[n].get('command') or [])
        return entries

    def ctest_targets(self, bdir, entry):
        """What a ctest entry's command names in the build directory and ninja builds: a program, an object; the
        outputs a list file of the build directory the command names holds, one a line (a file CMake wrote, such as
        tests/shared_exports_programs.txt, the test programs' objects shared_exports reads: DESIGN 1615); and where
        it names the build directory itself (an install of the build, a build of a target in it), the files the
        build's install step copies from the directory (cmake_install.cmake)."""
        outputs = ninja_outputs(bdir) or set()
        prefixes = sorted({bdir, os.path.realpath(bdir)})
        want, whole = [], False
        pieces = []
        for arg in entry.get('command') or []:
            for piece in str(arg).split(';'):
                if piece.startswith('-') and '=' in piece:
                    piece = piece.split('=', 1)[1]
                pieces.append(piece)

        def take(p):
            for pre in prefixes:
                if p.rstrip('/') == pre:
                    return 'whole'
                if p.startswith(pre + '/'):
                    rel = os.path.normpath(p[len(pre) + 1:])
                    if rel in outputs:
                        if rel not in want:
                            want.append(rel)
                        return 'output'
                    return rel
            return None

        for p in pieces:
            got = take(p)
            if got == 'whole':
                whole = True
            elif got not in (None, 'output'):
                # a file of the build directory that no edge makes: a list, whose lines that are outputs are built
                for line in list_lines(os.path.join(bdir, got)):
                    take(line)
        if whole:
            for d, dirs, files in os.walk(bdir):
                dirs[:] = [x for x in dirs if x != 'CMakeFiles']
                if 'cmake_install.cmake' not in files:
                    continue
                with open(os.path.join(d, 'cmake_install.cmake'), errors='replace') as f:
                    for m in re.finditer(r'"(/[^"]+)"', f.read()):
                        for pre in prefixes:
                            if m.group(1).startswith(pre + '/'):
                                rel = os.path.normpath(m.group(1)[len(pre) + 1:])
                                if rel in outputs and rel not in want:
                                    want.append(rel)
        return want

    def run_ctest(self, req, bdir, run, entry):
        """Runs the entry; what its command names was built by the request's build (serve_build)."""
        name = run['name']
        steps = []
        targets = entry.get('built', [])
        log = self.log_path('ctest %s' % name)
        meter_log = log[:-4] + '.meter'
        open(meter_log, 'w').close()
        cap = self.cap(run)
        env = dict(os.environ, CMAKE_BUILD_PARALLEL_LEVEL=str(self.jobs(req)))
        env[METER_ENV] = meter_log
        cmd = ['ctest', '--test-dir', bdir, '-R', '^%s$' % re.escape(name), '--output-on-failure',
               '--no-tests=error', '--timeout', str(cap)]
        code, seconds, timed_out, _ = run_capped(cmd, log, cap + 60, cwd=bdir, env=env)
        step, text = self.step_from('ctest %s' % name, 'ctest', log, code, seconds, timed_out,
                                    r'\*\*\*Failed|\*\*\*Timeout|\*\*\*Exception|Not Run|No tests were found|'
                                    r'Errors while running CTest|Could not find executable')
        inner = read_meter(meter_log)
        step.update(test=name, built=targets, tail=text.splitlines()[-40:], inner_build=inner,
                    passed=bool(re.search(r'100% tests passed', text)))
        steps.append(step)
        return steps

    # --- the new tests on the old code -------------------------------------------------------------------------

    def run_old_code(self, rid, req, bdir, run, about, result):
        """The new tests on the old code, laid by serve_build: about names the test files and the revision."""
        files = about['test_files']
        bstep = self.build(req, bdir, [run['program']], 'build old code + tests of %s%s' % (
            req['branch'], ' over %s' % about['revision'][:12] if about.get('revision') else ''))
        bstep['files'] = files
        bstep['old_code'] = about
        if not bstep['ok']:
            bstep.update(name='old code: the new tests do not build on the old code', kind='old_code')
            return [bstep]
        self.hand(result, bdir, run['program'], 'old_' + run['program'], 'old')
        if not run.get('run'):
            return [bstep]
        name = 'old code %s' % run['program']
        log = self.log_path(name)
        prog = self.find_program(bdir, run['program'])
        # without --gtest_brief: the log keeps each test's `[ RUN      ]` line, so that a program a signal ends (exit
        # -N, which no `[  FAILED  ]` line follows) names the test it ended in (package 1540, tools/progress_check.py)
        cmd = [prog] + (['--gtest_filter=' + run['filter']] if run.get('filter') else [])
        code, seconds, timed_out, _ = run_capped(cmd, log, self.cap(run), cwd=self.tree)
        failed_as_expected = code != 0 and not timed_out
        step, _ = self.step_from(name, 'old_code', log, code, seconds, timed_out,
                                 r'^\[  FAILED  \]|: Failure$', after=3, ok=failed_as_expected)
        with open(log, errors='replace') as f:
            step['failing'] = failing_lines(f.read(), r'^\[  FAILED  \]|: Failure$', 3)
        step['expected'] = 'fail'
        step['verdict'] = ('failed on the old code, as expected' if failed_as_expected else
                           'TIMEOUT on the old code' if timed_out else 'the new tests PASS on the old code')
        step['files'] = files
        step['old_code'] = about
        return [bstep, step]

    # --- measuring the tip against the package -------------------------------------------------------------------

    def run_measure(self, rid, req, bdir, run, i, result):
        ab = result['handover']['dir']
        log = self.log_path('measure %s' % run['program'])
        bins = {'A': os.path.join(ab, 'A_' + run['program']), 'B': os.path.join(ab, 'B_' + run['program'])}
        fields = run['fields']
        cases = []
        all_ok = True
        start = time.monotonic()

        def once(side, case):
            tlog = log + '.time'
            open(tlog, 'w').close()
            # as the side's handed-over command runs it: in its tree copy, its tree and helpers named by the two
            # variables the tests read first (the only variables under env -i)
            prog = result['handover']['programs']['%s_%s' % (side, run['program'])]
            cmd = ['env', '-i', '%s=%s' % (SOURCE_ENV, prog['tree']), '%s=%s' % (HELPER_ENV, prog['helpers']),
                   '/usr/bin/time', '-l', '-o', tlog, bins[side]] + case.get('args', [])
            l0 = load()
            before = os.path.getsize(log) if os.path.exists(log) else 0
            code, seconds, timed_out, _ = run_capped(cmd, log, self.cap(run), cwd=prog['tree'])
            with open(log, errors='replace') as f:
                f.seek(before)
                out = f.read()
            with open(tlog, errors='replace') as f:
                t = f.read()
            m = re.search(r'(\d+)\s+maximum resident set size', t)
            values = {}
            for fld in fields:
                found = re.findall(r'(?:^|[\s|,])%s=([-+0-9.eE]+)' % re.escape(fld), out)
                values[fld] = float(found[-1]) if found else None
            return {'exit': code, 'timed_out': timed_out, 'seconds': seconds, 'load': l0,
                    'maxrss': int(m.group(1)) if m else None, 'fields': values}

        for case in run['cases']:
            entry = {'name': case['name'], 'args': case.get('args', []), 'A': [], 'B': []}
            for _ in range(run.get('warmup', 1)):
                once('A', case)
                once('B', case)
            pairs = run.get('runs', 2)
            for k in range(pairs):
                entry['A'].append(once('A', case))
                entry['B'].append(once('B', case))
            if spread_over(entry, fields, 0.02):
                entry['A'].append(once('A', case))
                entry['B'].append(once('B', case))
                entry['third_pair'] = True
            for side in 'AB':
                for r in entry[side]:
                    if r['exit'] != 0 or r['timed_out'] or any(r['fields'][f] is None for f in fields):
                        all_ok = False
            entry['ratio_B_over_A'] = {}
            for fld in fields + ['maxrss']:
                a = mean([r['fields'].get(fld) if fld != 'maxrss' else r['maxrss'] for r in entry['A']])
                b = mean([r['fields'].get(fld) if fld != 'maxrss' else r['maxrss'] for r in entry['B']])
                entry['ratio_B_over_A'][fld] = round(b / a, 4) if a and b is not None else None
            cases.append(entry)
        step = {'name': 'measure %s' % run['program'], 'kind': 'measure', 'ok': all_ok, 'exit': 0 if all_ok else 1,
                'seconds': round(time.monotonic() - start, 2), 'timed_out': False, 'log': log,
                'binaries': bins, 'cases': cases,
                'failing': [] if all_ok else ['a run ended badly or lacked a named field: see "cases"']}
        return step



def handed_program(comp, src, dst, packed, seconds, helpers):
    """The answer's entry of a program handed over as dst from src, of the composition comp (its tree and helpers in
    the hand-over): the environment and the command that run it in its tree copy, what was packed of its debug
    information, and the entries of the helpers' directory it uses."""
    return {'built': src, 'path': dst, 'tree': comp['tree'], 'helpers': comp['helpers'], 'from': comp['from'],
            'env': {SOURCE_ENV: comp['tree'], HELPER_ENV: comp['helpers']},
            'debug_info': {'packed': packed, 'seconds': seconds}, 'helper_files': sorted(helpers),
            'command': 'cd %s && %s=%s %s=%s %s' % (shlex.quote(comp['tree']), SOURCE_ENV, shlex.quote(comp['tree']),
                                                    HELPER_ENV, shlex.quote(comp['helpers']), shlex.quote(dst))}


def clone_copy(src, dst):
    """src copied to dst as a clone where the file system makes one (APFS clonefile through cp -c, a reflink on
    Linux), a plain copy elsewhere; a directory is copied whole."""
    flags = ['-c'] if sys.platform == 'darwin' else ['--reflink=auto']
    r = subprocess.run(['cp', '-p', '-R'] + flags + [src, dst], capture_output=True, text=True)
    if r.returncode != 0:
        if os.path.isdir(src):
            shutil.copytree(src, dst, symlinks=True)
        else:
            shutil.copy2(src, dst)


MACHO_MAGIC = {b'\xcf\xfa\xed\xfe', b'\xce\xfa\xed\xfe', b'\xca\xfe\xba\xbe', b'\xbe\xba\xfe\xca'}
ELF_MAGIC = b'\x7fELF'


def is_object_file(path):
    """A Mach-O or ELF file: a program, a shared library, a plugin."""
    try:
        with open(path, 'rb') as f:
            head = f.read(4)
    except OSError:
        return False
    return head in MACHO_MAGIC or head == ELF_MAGIC


def under(path, prefixes):
    return path is not None and any(path == p or path.startswith(p + os.sep) for p in prefixes)


def load_commands(path):
    """(the run-path entries, the libraries it links) of a Mach-O file, as the file names them (otool -l); of an
    ELF file, its RUNPATH/RPATH and NEEDED entries (readelf -d)."""
    rpaths, libs = [], []
    if sys.platform == 'darwin':
        out = subprocess.run(['otool', '-l', path], capture_output=True, text=True).stdout
        cmd = None
        for line in out.splitlines():
            t = line.split()
            if len(t) >= 2 and t[0] == 'cmd':
                cmd = t[1]
            elif len(t) >= 2 and t[0] == 'path' and cmd == 'LC_RPATH':
                rpaths.append(line.split('path', 1)[1].rsplit('(offset', 1)[0].strip())
            elif len(t) >= 2 and t[0] == 'name' and cmd in ('LC_LOAD_DYLIB', 'LC_LOAD_WEAK_DYLIB',
                                                           'LC_REEXPORT_DYLIB', 'LC_LAZY_LOAD_DYLIB'):
                libs.append(line.split('name', 1)[1].rsplit('(offset', 1)[0].strip())
    else:
        out = subprocess.run(['readelf', '-d', path], capture_output=True, text=True).stdout
        for line in out.splitlines():
            m = re.search(r'\((RUNPATH|RPATH|NEEDED)\).*\[(.*)\]', line)
            if m and m.group(1) == 'NEEDED':
                libs.append(m.group(2))
            elif m:
                rpaths += m.group(2).split(':')
    return rpaths, libs


def expand_loader(path, binary):
    for token in ('@loader_path', '@executable_path', '$ORIGIN'):
        if path.startswith(token):
            return os.path.normpath(os.path.dirname(binary) + path[len(token):])
    return path


def resolve_library(name, binary, rpaths):
    """Where a linked library name of binary is found when binary runs where it was built; None when not found."""
    if name.startswith('@rpath/'):
        for r in rpaths:
            cand = os.path.join(expand_loader(r, binary), name[len('@rpath/'):])
            if os.path.exists(cand):
                return cand
        return None
    if name.startswith('@'):
        cand = expand_loader(name, binary)
        return cand if os.path.exists(cand) else None
    if os.path.isabs(name):
        return name
    for r in rpaths:   # ELF: a NEEDED soname looked up along the run path
        cand = os.path.join(expand_loader(r, binary), name)
        if os.path.exists(cand):
            return cand
    return None


N_OSO = 0x66   # the stab of a debug map's object file (Mach-O nlist n_type)


def macho_tables(data):
    """Of a Mach-O file (thin or universal): the byte ranges of its symbol tables' string tables (LC_SYMTAB's
    stroff and strsize), and what its debug map names: the N_OSO stabs, each the path of an object file or an
    archive member `lib.a(member.o)` it was linked from and the modification time the linker read for it (n_value).
    From the file format's own structures: the header, the load commands, nlist and nlist_64. A string table is
    given only where it lies whole inside the image's __LINKEDIT segment (LC_SEGMENT, LC_SEGMENT_64: its fileoff and
    filesize), where the linker puts it; a table anywhere else, or load commands that do not read, give no range, and
    the caller then reads the whole file (DESIGN 1327: a range is what the scan for paths leaves out)."""
    import struct
    ranges, oso = [], []

    def thin(base):
        magic = data[base:base + 4]
        if magic not in (b'\xcf\xfa\xed\xfe', b'\xce\xfa\xed\xfe'):
            return
        wide = magic == b'\xcf\xfa\xed\xfe'
        tables, linkedit = [], None
        try:
            ncmds, = struct.unpack_from('<I', data, base + 16)
            at = base + (32 if wide else 28)
            for _ in range(ncmds):
                if at + 8 > len(data):
                    break
                cmd, size = struct.unpack_from('<II', data, at)
                if cmd in (0x1, 0x19) and data[at + 8:at + 24].rstrip(b'\x00') == b'__LINKEDIT':
                    if cmd == 0x19:   # LC_SEGMENT_64: segname[16], vmaddr, vmsize, fileoff, filesize (64-bit)
                        fileoff, filesize = struct.unpack_from('<QQ', data, at + 40)
                    else:             # LC_SEGMENT: the same, 32-bit
                        fileoff, filesize = struct.unpack_from('<II', data, at + 32)
                    linkedit = (base + fileoff, base + fileoff + filesize)
                elif cmd == 0x2 and at + 24 <= len(data):   # LC_SYMTAB
                    symoff, nsyms, stroff, strsize = struct.unpack_from('<IIII', data, at + 8)
                    tables.append((base + stroff, base + stroff + strsize))
                    width = 16 if wide else 12
                    for k in range(nsyms):
                        e = base + symoff + k * width
                        if e + width > len(data):
                            break
                        strx, ntype, _, _, value = struct.unpack_from('<IBBHQ' if wide else '<IBBHI', data, e)
                        if ntype == N_OSO and strx < strsize:
                            s = base + stroff + strx
                            end = data.find(b'\x00', s, base + stroff + strsize)
                            oso.append((data[s:end if end >= 0 else base + stroff + strsize].decode(
                                errors='replace'), value))
                if size < 8:
                    break
                at += size
        except struct.error:
            return   # load commands that do not read: no range, the whole file is read
        if linkedit:
            ranges.extend(t for t in tables if linkedit[0] <= t[0] <= t[1] <= linkedit[1])

    try:
        if data[:4] in (b'\xca\xfe\xba\xbe',):   # universal: big-endian fat_arch entries
            n, = struct.unpack_from('>I', data, 4)
            for k in range(min(n, 64)):
                off, = struct.unpack_from('>I', data, 8 + k * 20 + 8)
                thin(off)
        else:
            thin(0)
    except struct.error:
        pass
    return ranges, oso


def elf_tables(data):
    """Of an ELF file: the byte ranges of its sections that are not loaded (no SHF_ALLOC: .debug_*, .symtab,
    .strtab, .comment), where a program built with -g records its compile directory and source names. UNTESTED
    on an ELF system: checked here on an object file only."""
    import struct
    if data[:4] != b'\x7fELF' or len(data) < 64:
        return []
    wide, end = data[4] == 2, '<' if data[5] == 1 else '>'
    if wide:
        shoff, = struct.unpack_from(end + 'Q', data, 0x28)
        shentsize, shnum = struct.unpack_from(end + 'HH', data, 0x3A)
    else:
        shoff, = struct.unpack_from(end + 'I', data, 0x20)
        shentsize, shnum = struct.unpack_from(end + 'HH', data, 0x2E)
    ranges = []
    for k in range(shnum):
        h = shoff + k * shentsize
        if h + shentsize > len(data):
            break
        if wide:
            stype, flags, _, off, size = struct.unpack_from(end + 'IQQQQ', data, h + 4)
        else:
            stype, flags, _, off, size = struct.unpack_from(end + 'IIIII', data, h + 4)
        if stype != 8 and not flags & 0x2:   # SHT_NOBITS holds no bytes; SHF_ALLOC is loaded
            ranges.append((off, off + size))
    return ranges


def debug_map(path):
    """What a Mach-O program's debug map names (N_OSO): (path, the modification time recorded), [] for any other
    file."""
    with open(path, 'rb') as f:
        return macho_tables(f.read())[1]


def embedded_paths(path, prefixes):
    """Every string in what the file loads that begins with one of the prefixes: the paths it has compiled in and
    may open when it runs. The symbol table's strings (a Mach-O file's string table, an ELF file's sections that
    are not loaded) are left out: a debug map there names the objects, archive members and source directories
    the program was built from (as N_OSO and N_SO stabs; in ELF, DWARF's compile directory and names), which are
    no helper of it (debug_map counts what a program's stack traces read from them)."""
    with open(path, 'rb') as f:
        raw = f.read()
    data = bytearray(raw)
    for lo, hi in macho_tables(raw)[0] + elf_tables(raw):
        lo, hi = max(0, lo), min(len(data), hi)
        if lo < hi:
            data[lo:hi] = bytes(hi - lo)
    found = set()
    for pre in prefixes:
        for m in re.finditer(re.escape(pre.encode()) + rb'(?:/[^\x00\s"\']*)?', data):
            found.add(m.group(0).decode(errors='replace'))
    return found


def relink(copy, helpers, rpaths, absolute_libs):
    """Points a handed-over copy's run paths into the build directory at the helpers' directory, and its links
    to a library of the build directory by an absolute name at that library's copy there; signs the copy again
    (an ad-hoc signature: arm64 runs no unsigned code). macOS only; elsewhere such a copy is refused."""
    if sys.platform != 'darwin':
        raise Refused('%s links a library of the build directory by %s: no hand-over of it on this system yet'
                      % (os.path.basename(copy), ', '.join(rpaths + [l for l, _ in absolute_libs])))
    rel = os.path.relpath(helpers, os.path.dirname(copy))
    new = '@loader_path' + ('' if rel == '.' else '/' + rel)
    args = []
    for k, r in enumerate(rpaths):
        args += ['-rpath', r, new] if k == 0 else ['-delete_rpath', r]
    for lib, where in absolute_libs:
        args += ['-change', lib, new + '/' + os.path.basename(where)]
    for cmd in (['install_name_tool'] + args + [copy], ['codesign', '--force', '-s', '-', copy]):
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            raise Refused('%s of the copy %s: %s' % (cmd[0], copy, (r.stderr or r.stdout).strip()[:300]))


def empty_submodules(tree):
    """The submodules of the checkout (gitlinks, mode 160000) whose directory holds nothing."""
    out = subprocess.run(['git', '-C', tree, 'ls-files', '-s'], capture_output=True, text=True,
                         env=git_env()).stdout
    empty = []
    for line in out.splitlines():
        if line.startswith('160000 ') and '\t' in line:
            path = line.split('\t', 1)[1]
            full = os.path.join(tree, path)
            if not os.path.isdir(full) or not os.listdir(full):
                empty.append(path)
    return empty


def read_meter(path):
    """The units compiled and the compilers' user and sys seconds a meter file records."""
    units, probes, user, sys_ = 0, 0, 0.0, 0.0
    if os.path.exists(path):
        with open(path) as f:
            for line in f:
                try:
                    m = json.loads(line)
                except ValueError:
                    continue
                if m.get('kind') != 'compile':
                    continue
                if 'CMakeScratch' in m['out'] or 'CMakeTmp' in m['out'] or 'cmTC_' in m['out']:
                    probes += 1   # the configure's own compiler checks, no unit of the build
                    continue
                units += 1
                user += m['user']
                sys_ += m['sys']
    return {'units': units, 'compile_user': round(user, 3), 'compile_sys': round(sys_, 3), 'configure_checks': probes}


def mean(values):
    values = [v for v in values if v is not None]
    return sum(values) / len(values) if values else None


def spread_over(entry, fields, limit):
    for side in 'AB':
        for fld in fields:
            vals = [r['fields'].get(fld) for r in entry[side]]
            if len(vals) >= 2 and None not in vals and min(vals) > 0 and max(vals) / min(vals) - 1 > limit:
                return True
    return False


def units_by_dir(objects):
    counts = {}
    for o in objects:
        m = re.search(r'\.dir/(.*)/[^/]+$', o)
        key = m.group(1) if m else os.path.dirname(o)
        counts[key] = counts.get(key, 0) + 1
    return dict(sorted(counts.items(), key=lambda kv: -kv[1])[:40])


CHECK_FAILING = {
    'rules_lint': r'\[NEW\]|: a rules-lint mark |: error: |^== unit failed|'
                  r'^rules_lint: .*(could not|did not build|needs|'
                  r'no commit|differ from the memo)|^Traceback|^\w+Error',
    'coro_stack_spill': r': use at 0x|^coro_stack_spill: .*(failed|no |not )|^Traceback',
    'include_cleaner': r': (remove|add) <(?!.*\[baselined\])|: error: |^include_cleaner: .*(no |not )|^Traceback',
    'layout_asserts': r'^OUT OF DATE |^    [-+]|^Traceback',
    'gcc_check': r'\[NEW\]$|^== unit failed|^gcc_check: no |^Traceback',
    'header_budget': r'^header_budget: (?!\d+ headers, )|^Traceback',
}


def option_value(args, name):
    """The value of an option of a command's arguments, given as `name value` or `name=value`; None without it."""
    for k, a in enumerate(args):
        if a == name and k + 1 < len(args):
            return args[k + 1]
        if a.startswith(name + '='):
            return a[len(name) + 1:]
    return None


HEADER_INCLUDE = re.compile(r'^\s*#\s*include\s*(?:"([^"]+)"|<([^>]+)>)', re.M)


def header_graph(tree, then=None):
    """{header: [the headers its #include lines name]} of every header under sgcl/, read as text as
    tools/header_budget.py reads them: an angled name from the root, a quoted one beside the including header first.
    Each branch of an #if counts. then: {header: its text, or None where it did not exist} laid over the tree's
    files, so that the graph of another commit is read from its changed headers alone."""
    texts = {}
    for d, _, files in os.walk(os.path.join(tree, 'sgcl')):
        for f in files:
            if f.endswith(HEADER_SUFFIXES):
                texts[os.path.relpath(os.path.join(d, f), tree).replace(os.sep, '/')] = None
    for h, text in (then or {}).items():
        if text is None:
            texts.pop(h, None)       # a header that commit does not hold
        else:
            texts[h] = text
    graph = {}
    for h, text in texts.items():
        if text is None:
            with open(os.path.join(tree, h), encoding='utf-8', errors='replace') as fh:
                text = fh.read()
        out = []
        for m in HEADER_INCLUDE.finditer(text):
            if m.group(2) is not None:
                target = os.path.normpath(m.group(2))
            else:
                beside = os.path.normpath(os.path.join(os.path.dirname(h), m.group(1)))
                target = beside if beside.replace(os.sep, '/') in texts else os.path.normpath(m.group(1))
            out.append(target.replace(os.sep, '/'))
        graph[h] = out
    return graph


def header_includers(tree, names):
    """Every header under sgcl/ whose #include lines reach one of names (paths from the root, a removed header
    among them), directly or through other headers of sgcl/ (header_graph)."""
    by = {}
    for h, targets in header_graph(tree).items():
        for t in targets:
            by.setdefault(t, set()).add(h)
    seen, todo = set(), list(names)
    while todo:
        n = todo.pop()
        for h in by.get(n, ()):
            if h not in seen:
                seen.add(h)
                todo.append(h)
    return seen - set(names)


def public_reach(graph):
    """The headers of graph a public header (one with no detail/ in its path) reaches, itself included: the
    reachability tools/header_budget.py's structure rule reads ("no public header includes it")."""
    seen, stack = set(), [h for h in graph if 'detail' not in h.split('/')]
    while stack:
        h = stack.pop()
        if h in seen:
            continue
        seen.add(h)
        stack.extend(t for t in graph.get(h, ()) if t in graph)
    return seen


def budget_table(texts):
    """({header: (lines, ms, the row's text)}, [the other lines' texts, sorted]) of the header budget's table files'
    texts, read as tools/header_budget.py reads them: a row is a line whose first word is none of its keywords."""
    rows, other = {}, []
    for text in texts:
        for raw in text.splitlines():
            line, _, comment = raw.partition('#')
            words = line.split()
            if not words:
                continue
            said = ' '.join(words) + (' # ' + comment.strip() if comment.strip() else '')
            if words[0] in BUDGET_KEYWORDS:
                other.append(said)
            elif len(words) >= 3:
                rows[words[0]] = (None if words[1] == '-' else words[1], None if words[2] == '-' else words[2], said)
    return rows, sorted(other)


def budget_selection(tree, tip, changed, removed, script):
    """What the header budget reads for a change (DESIGN 1468): (the headers named, the lines saying why, whether
    every header the table checks is read instead, the composition's rows). The headers under sgcl/ the change
    changes or removes and every header that includes one of them; the headers of the rows it changes; the whole
    table when it changes the tool or a line of the table that is no row (check, via, inline, hot, flags)."""
    touched = set(changed) | set(removed)
    why, whole = [], False
    tables_now = [BUDGET_TABLE] + sorted(
        BUDGET_TABLES + f for f in (os.listdir(os.path.join(tree, BUDGET_TABLES))
                                    if os.path.isdir(os.path.join(tree, BUDGET_TABLES)) else ()) if f.endswith('.txt'))
    texts = []
    for p in tables_now:
        if os.path.isfile(os.path.join(tree, p)):
            with open(os.path.join(tree, p), encoding='utf-8', errors='replace') as f:
                texts.append(f.read())
    rows, other = budget_table(texts)
    row_heads = set()
    if script in touched:
        whole = True
        why.append('header_budget: the change touches %s: every header the table checks' % script)
    if any(p == BUDGET_TABLE or (p.startswith(BUDGET_TABLES) and p.endswith('.txt')) for p in touched):
        listed = git(tree, 'ls-tree', '-r', '--name-only', tip, '--', BUDGET_TABLE, BUDGET_TABLES, check=False)
        then = [git(tree, 'show', '%s:%s' % (tip, p), check=False) for p in
                sorted(p for p in listed.splitlines() if p == BUDGET_TABLE or p.endswith('.txt'))]
        then_rows, then_other = budget_table(then)
        if then_other != other:
            whole = True
            why.append('header_budget: the change touches a line of the table that is no row: every header the table '
                       'checks')
        row_heads = {h for h in set(rows) | set(then_rows) if (rows.get(h) or (0, 0, ''))[2] !=
                     (then_rows.get(h) or (0, 0, ''))[2]}
        if row_heads:
            why.append('header_budget: %d rows of the table changed: %s' % (len(row_heads),
                                                                             ' '.join(sorted(row_heads))))
    heads = sorted(p for p in touched if p.startswith('sgcl/') and p.endswith(HEADER_SUFFIXES))
    includers = header_includers(tree, heads) if heads else set()
    if heads:
        why.append('header_budget: %d headers of sgcl/ changed or removed, %d headers include them' % (
            len(heads), len(includers)))
    # a header a public header reached at the tip and none reaches now: the tool's structure rule reads it only when
    # it is named (review of round 0, D1: a public header dropping its last include of a detail header)
    orphans = set()
    if heads:
        at_tip = set(git(tree, 'ls-tree', '-r', '--name-only', tip, '--', *heads, check=False).splitlines())
        then = {h: git(tree, 'show', '%s:%s' % (tip, h), check=False) if h in at_tip else None for h in heads}
        orphans = public_reach(header_graph(tree, then)) - public_reach(header_graph(tree))
        orphans = {h for h in orphans if os.path.isfile(os.path.join(tree, h))}
        if orphans:
            why.append('header_budget: %d headers no public header reaches since the change: %s' % (
                len(orphans), ' '.join(sorted(orphans))))
    named = sorted(h for h in set(heads) | includers | row_heads | orphans if os.path.isfile(os.path.join(tree, h)))
    return named, why, whole, rows


def inline_rows(path, tree):
    """The rows of a list of tools/inline_audit.py, each header named from the tree's root."""
    out = []
    roots = [os.path.normpath(tree) + os.sep, os.path.realpath(tree) + os.sep]
    if not os.path.isfile(path):
        return out
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            parts = line.rstrip('\n').split('\t')
            if len(parts) != 9:
                continue
            h = os.path.normpath(parts[0])
            for r in roots:
                if h.startswith(r):
                    h = h[len(r):]
                    break
            out.append({'header': h.replace(os.sep, '/'), 'first': int(parts[1]), 'last': int(parts[2]),
                        'lines': int(parts[3]), 'name': parts[4], 'template': parts[5] == '1',
                        'constexpr': parts[6] == '1', 'coroutine': parts[7] == '1', 'lambda': parts[8] == '1'})
    return out


LINT_MARK_LINE = re.compile(r'^  (.+?):(\d+): (a rules-lint mark .*)$')


def lint_refusals(text, rows_path, changed):
    """What a run of the rules lint over the whole tree refuses, as the merge gate's run refuses it: every row of its
    JSON in the state NEW (a gate code's finding against the baseline) and every mark of its section `== marks` (a
    mark with no finding on its line, or without a reason); never an information row, a baselined or a marked one.
    Each named with whether its file is one the package changed. {"refused": [...], "refused_in_change": n,
    "refused_elsewhere": n}, "rows_unread" where the JSON does not read."""
    changed = set(changed)
    refused = []
    try:
        with open(rows_path) as f:
            rows = json.load(f)
    except (OSError, ValueError) as e:
        rows = []
        unread = str(e)[:200]
    else:
        unread = None
    for r in rows if isinstance(rows, list) else []:
        if isinstance(r, dict) and r.get('state') == 'NEW':
            refused.append({'kind': 'new', 'code': r.get('code'), 'file': r.get('file'), 'line': r.get('line'),
                            'text': '; '.join((r.get('details') or [])[:2])[:300]})
    in_marks = False
    for line in text.splitlines():
        if line == '== marks':
            in_marks = True
            continue
        if in_marks:
            m = LINT_MARK_LINE.match(line)
            if not m:
                in_marks = line.startswith('  ')
                continue
            refused.append({'kind': 'mark', 'code': None, 'file': m.group(1), 'line': int(m.group(2)),
                            'text': m.group(3)})
    for r in refused:
        r['in_change'] = r['file'] in changed
    refused.sort(key=lambda r: (not r['in_change'], r['file'] or '', r['line'] or 0))
    out = {'refused': refused[:FAILING_MAX], 'refused_in_change': sum(r['in_change'] for r in refused),
           'refused_elsewhere': sum(not r['in_change'] for r in refused)}
    if unread:
        out['rows_unread'] = unread
    return out


def parse_check(which, text):
    """The counts of a check's summary line, what it read and whether it read anything (DESIGN 1311). The lines
    are the tools' own: rules_lint's "N units (...) in ...", "no unit to read"; coro_stack_spill's "N objects, K
    clones with a finding", "no object to read"; include_cleaner's "--changed ...: N files of the change, M that
    include", "nothing to read", "N files, configurations ...; R removals, A additions, X new, B baselined, C not
    compiling"."""
    lines = text.splitlines()
    out = {'read': None, 'nothing_to_read': False, 'counts': {}, 'summary': None, 'selection': []}
    if which == 'rules_lint':
        out['reads'] = 'units'
        for line in lines:
            m = re.search(r'rules_lint: (\d+) units \(([^)]*)\) in (\d+) s \(configure (\d+) s\), (\d+) new, '
                         r'(\d+) baselined, (\d+) marked, (\d+) fallback.*?; per code: ?(.*)$', line)
            if m:
                out['read'] = int(m.group(1))
                out['read_kinds'] = m.group(2)
                out['counts'] = {'new': int(m.group(5)), 'baselined': int(m.group(6)), 'marked': int(m.group(7)),
                                 'fallback': int(m.group(8)), 'seconds': int(m.group(3)),
                                 'configure_seconds': int(m.group(4)),
                                 'per_code': dict(kv.split('=', 1) for kv in m.group(9).split() if '=' in kv)}
                out['summary'] = line[m.start():]
            elif re.search(r'rules_lint: .*no unit to read', line):
                out['read'] = 0
                out['nothing_to_read'] = True
                out['summary'] = line
            elif line.startswith('rules_lint:'):
                out['selection'].append(line)
    elif which == 'coro_stack_spill':
        out['reads'] = 'objects'
        for line in lines:
            m = re.search(r'coro_stack_spill: (\d+) objects, (\d+) clones with a finding', line)
            if m:
                out['read'] = int(m.group(1))
                out['counts'] = {'clones_with_a_finding': int(m.group(2))}
                out['summary'] = line[m.start():]
            elif re.match(r'coro_stack_spill: (no object to read|no arm64 Mach-O object)', line):
                out['read'] = 0
                out['nothing_to_read'] = True
                out['summary'] = line
            elif re.match(r'coro_stack_spill: .*: skipped:', line):
                out['selection'].append(line)
    elif which == 'layout_asserts':
        out['reads'] = 'headers'
        out['stale'] = []
        for line in lines:
            m = re.search(r'(\d+) headers, (\d+) states, (\d+) handles, (\d+) structs \(([^)]*)\); '
                          r'out of date (\d+)\s*$', line)
            if m:
                out['read'] = int(m.group(1))
                out['counts'] = {'states': int(m.group(2)), 'handles': int(m.group(3)), 'structs': int(m.group(4)),
                                 'modules': m.group(5), 'out_of_date': int(m.group(6))}
                out['summary'] = line[m.start():]
            m = re.match(r'OUT OF DATE (\S+):\s*$', line)
            if m:
                out['stale'].append(m.group(1))
                out['selection'].append(line)
    elif which == 'gcc_check':
        out['reads'] = 'headers'
        units_failed = 0
        for line in lines:
            m = re.search(r'gcc_check: (\d+) headers, (\d+) findings \((\d+) errors, (\d+) warnings; (\d+) new, (\d+) '
                          r'baselined, (\d+) fixed\) in (\d+) s \(-j (\d+), (.*)\)\s*$', line)
            if m:
                out['read'] = int(m.group(1))
                out['counts'] = {'findings': int(m.group(2)), 'errors': int(m.group(3)), 'warnings': int(m.group(4)),
                                 'new': int(m.group(5)), 'baselined': int(m.group(6)), 'fixed': int(m.group(7)),
                                 'seconds': int(m.group(8))}
                out['compiler_version'] = m.group(10)
                out['summary'] = line[m.start():]
            m = re.search(r'gcc_check: memo (\S+): (\d+) hits, (\d+) misses, (\d+) not memoized, (\d+) stored', line)
            if m:
                out['memo'] = {'hits': int(m.group(2)), 'misses': int(m.group(3)), 'not_memoized': int(m.group(4)),
                               'stored': int(m.group(5))}
                out['selection'].append(line[m.start():])
            if line.startswith('== unit failed: '):
                units_failed += 1
                out['selection'].append(line)
            elif line.endswith('[NEW]'):
                out['selection'].append(line)
        if out['summary']:
            out['counts']['units_failed'] = units_failed
    elif which == 'header_budget':
        out['reads'] = 'headers'
        out['rows'] = []
        for line in lines:
            m = re.search(r'header_budget: (\d+) headers, (\d+) failed \((\d+) s\)\s*$', line)
            if m:
                out['read'] = int(m.group(1))
                out['counts'] = {'failed': int(m.group(2)), 'seconds': int(m.group(3))}
                out['summary'] = line[m.start():]
                continue
            m = re.match(r'^(\S+)\s+(\S+) lines\s+(\S+) ms(  FAIL)?\s*$', line)
            if m:
                out['rows'].append({'header': m.group(1), 'lines': None if m.group(2) == '-' else int(m.group(2)),
                                    'ms': None if m.group(3) == '-' else int(m.group(3)), 'fail': bool(m.group(4))})
            elif line.startswith('header_budget: '):
                out['selection'].append(line)
    else:
        out['reads'] = 'files'
        for line in lines:
            m = re.search(r'include_cleaner: (\d+) files, configurations (\S+); (\d+) removals, (\d+) additions, '
                         r'(\d+) new, (\d+) baselined, (\d+) not compiling', line)
            if m:
                out['read'] = int(m.group(1))
                out['counts'] = {'removals': int(m.group(3)), 'additions': int(m.group(4)), 'new': int(m.group(5)),
                                 'baselined': int(m.group(6)), 'not_compiling': int(m.group(7)),
                                 'configurations': m.group(2)}
                out['summary'] = line[m.start():]
            elif re.search(r'include_cleaner: .*nothing to read', line):
                out['read'] = 0
                out['nothing_to_read'] = True
                out['summary'] = line
            elif line.startswith('include_cleaner: --changed'):
                out['selection'].append(line)
    out['selection'] = out['selection'][:40]
    return out


CMAKE_ARG = re.compile(r'\[(=*)\[(.*?)\]\1\]|"((?:\\.|[^"\\])*)"|([^\s()"]+)', re.S)


def ctest_commands(bdir):
    """{name: [the command's arguments]} of every add_test of the CTestTestfile.cmake files under bdir (CMake's
    bracket, quoted and unquoted arguments)."""
    out = {}
    for d, dirs, files in os.walk(bdir):
        dirs[:] = [x for x in dirs if x != 'CMakeFiles']
        if 'CTestTestfile.cmake' not in files:
            continue
        with open(os.path.join(d, 'CTestTestfile.cmake'), errors='replace') as f:
            text = f.read()
        for m in re.finditer(r'^add_test\((.*)\)\s*$', text, re.M):
            args = []
            for a in CMAKE_ARG.finditer(m.group(1)):
                if a.group(2) is not None:
                    args.append(a.group(2))
                elif a.group(3) is not None:
                    args.append(re.sub(r'\\(.)', r'\1', a.group(3)))
                else:
                    args.append(a.group(4))
            if args:
                out.setdefault(args[0], args[1:])
    return out


LIST_LIMIT = 16 << 20   # a list file a ctest command names: a text file of the build, never larger


def list_lines(path):
    """The lines of a list file a ctest entry's command names in the build directory (stripped, not a `skip`
    line), or [] for a file that is no such list (an object, a file over LIST_LIMIT, one that does not read)."""
    try:
        if not os.path.isfile(path) or path.endswith(('.o', '.obj', '.a')) or os.path.getsize(path) > LIST_LIMIT:
            return []
        with open(path, encoding='utf-8', errors='strict') as f:
            return [l.strip() for l in f if l.strip() and not l.startswith('skip ')]
    except (OSError, UnicodeDecodeError):
        return []


def ninja_outputs(bdir):
    """Every output ninja knows in bdir (relative paths, normalised), or None without build.ninja."""
    if not os.path.exists(os.path.join(bdir, 'build.ninja')):
        return None
    r = subprocess.run(['ninja', '-C', bdir, '-t', 'targets', 'all'], capture_output=True, text=True)
    if r.returncode != 0:
        return None
    return {os.path.normpath(line.rsplit(': ', 1)[0]) for line in r.stdout.split('\n') if ': ' in line}


GRAPH_NODE = re.compile(r'^"(0x[0-9a-fA-F]+)" \[label="((?:[^"\\]|\\.)*)"(, shape=ellipse)?\]$')
GRAPH_ARROW = re.compile(r'^"(0x[0-9a-fA-F]+)" -> "(0x[0-9a-fA-F]+)"(?: \[(.*)\])?$')
# CMake's Ninja generator names a target's link rule <LANG>_<KIND>_LINKER__<target>_<build type>
LINK_RULE = re.compile(r'^[A-Z]+_(STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|MODULE|EXECUTABLE)_LINKER__(.+)$')
TABLES_SUFFIX = '_tables'   # sgcl_add_library makes every build of the library NAME beside its archive NAME_tables
# the output CMake's Ninja generator gives a custom target NAME in any directory (DIR/CMakeFiles/NAME, .util for its
# own targets such as install), beside the phony NAME that `ninja -t graph all` does not draw
UTILITY_OUTPUT = re.compile(r'^(?:.*/)?CMakeFiles/([A-Za-z0-9_][A-Za-z0-9_.+-]*?)(?:\.util)?$')


def build_graph(bdir, target):
    """The build graph of target in bdir as ninja draws it (`ninja -t graph`, which reads the manifest alone and
    writes nothing): {output: (rule, [its inputs, explicit and implicit; order-only ones left out])}, or None when
    ninja cannot draw it."""
    r = subprocess.run(['ninja', '-C', bdir, '-t', 'graph', target], capture_output=True, text=True)
    if r.returncode != 0:
        return None
    labels, rules, made, ins = {}, {}, {}, {}
    for line in r.stdout.split('\n'):
        m = GRAPH_NODE.match(line)
        if m:
            text = re.sub(r'\\(.)', r'\1', m.group(2))
            (rules if m.group(3) else labels)[m.group(1)] = text
            continue
        m = GRAPH_ARROW.match(line)
        if not m:
            continue
        a, b, attrs = m.group(1), m.group(2), m.group(3) or ''
        if 'style=dotted' in attrs:
            continue   # an order-only input: no part of what the edge links or compiles
        if 'arrowhead=none' in attrs:
            ins.setdefault(b, []).append(a)          # an input of the edge node b
        elif attrs.startswith('label="'):
            made[b] = (attrs[len('label=" '):-1], [a])   # an edge of one input and one output, drawn as one arrow
        else:
            made[b] = (a, None)                       # the edge node a makes b
    graph = {}
    for out, (how, single) in made.items():
        if out not in labels:
            continue
        if single is not None:
            graph[labels[out]] = (how, [labels[i] for i in single if i in labels])
        else:
            graph[labels[out]] = (rules.get(how, ''), [labels[i] for i in ins.get(how, []) if i in labels])
    return graph


def link_target(rule, build_type):
    """(the kind, the CMake target) a link rule of CMake's Ninja generator names, or None for another rule."""
    m = LINK_RULE.match(rule)
    if not m:
        return None
    name = m.group(2)
    tail = '_' + build_type
    return m.group(1), name[:-len(tail)] if name.endswith(tail) else name


def leaves_of_all(graph):
    """The outputs the target all reaches through its phony edges (the edges a build of all runs at its top), sorted,
    and {an output: the custom target above it} (DIR/CMakeFiles/x -> gen.txt: gen.txt -> x)."""
    leaves, seen, todo = [], set(), [ALL_TARGET]
    named = {}
    while todo:
        node = todo.pop()
        if node in seen:
            continue
        seen.add(node)
        rule, inputs = graph.get(node, (None, []))
        if rule == 'phony':
            m = UTILITY_OUTPUT.match(node)
            label = m.group(1) if m else node if node != ALL_TARGET and NAME.fullmatch(node) else named.get(node)
            if label:
                for i in inputs:
                    named.setdefault(i, label)
            todo.extend(reversed(inputs))
        elif rule:
            leaves.append(node)
    return sorted(leaves), named


def edges_left_of_all(bdir):
    """The step "nothing of all left": how many edges a dry run of all still plans in bdir, or None when ninja fails.
    A custom target's own output (DIR/CMakeFiles/NAME, a file its commands never write) runs at every build of all
    by CMake's design, so it is left out where it is absent once the main configuration built it: the dry run names
    every other output of all, which a piece that missed one leaves out of date. Such an output another output of all
    depends on still counts (ninja plans it for the other)."""
    graph = build_graph(bdir, ALL_TARGET)
    if graph is None or ALL_TARGET not in graph:
        return None
    leaves, _ = leaves_of_all(graph)
    always = [o for o in leaves if UTILITY_OUTPUT.match(o) and not os.path.exists(os.path.join(bdir, o))]
    if not always:
        return dry_run_edges(bdir, [ALL_TARGET])
    rest = [o for o in leaves if o not in always]
    return dry_run_edges(bdir, None, inputs=rest) if rest else 0


def configurations(bdir):
    """The configurations the target all of bdir builds, read from its build graph (DESIGN 1524, 1525): a build of
    the library is a library target T beside its archive T_tables, as sgcl_add_library makes every one (sgcl and
    each variant); every output all reaches (through its phony edges) belongs to the build of the library it links,
    a variant before the main one (a variant is a build all reaches only through the programs that link it), a
    library and its tables to it, anything else to the main configuration, which is the build of the library that
    all names itself and most outputs link. An output that is no link output is named by the custom target that
    makes it (DIR/CMakeFiles/NAME and the files under it), else by itself where it is a name. [{"configuration",
    "library", "targets", "main"}], the variants first by name, then the other builds all names itself by name, the
    main configuration last; or (None, why): no graph, an output no target names, no main build."""
    graph = build_graph(bdir, ALL_TARGET)
    if graph is None or ALL_TARGET not in graph:
        return None, 'ninja draws no graph of the target %s in %s' % (ALL_TARGET, bdir)
    btype = read_cache(bdir).get('CMAKE_BUILD_TYPE', '')
    leaves, named = leaves_of_all(graph)
    libs = {}   # output -> target, every library of the graph
    for out, (rule, _) in graph.items():
        lt = link_target(rule, btype)
        if lt and lt[0] != 'EXECUTABLE':
            libs[out] = lt[1]
    names = set(libs.values())
    builds = {o: t for o, t in libs.items() if t + TABLES_SUFFIX in names}
    build_names = set(builds.values())
    tables = {o: t[:-len(TABLES_SUFFIX)] for o, t in libs.items()
              if t.endswith(TABLES_SUFFIX) and t[:-len(TABLES_SUFFIX)] in build_names}
    in_all = set(leaves)
    leaf_builds = {t for o, t in builds.items() if o in in_all}

    def owner(out):
        if out in builds:
            return builds[out]
        if out in tables:
            return tables[out]
        linked = sorted({builds[i] for i in graph.get(out, ('', []))[1] if i in builds})
        variants = [t for t in linked if t not in leaf_builds]
        return (variants or linked or [None])[0]

    def name_of(out):
        lt = link_target(graph[out][0], btype)
        if lt:
            return lt[1]
        m = UTILITY_OUTPUT.match(out)   # a custom target's own output, or a file it makes: the target's name
        return m.group(1) if m else named.get(out) or (out if NAME.fullmatch(out) else None)

    unnamed = [o for o in leaves if name_of(o) is None]
    if unnamed:
        return None, 'an output of %s that no target names (a piece names targets): %s' % (
            ALL_TARGET, ', '.join(unnamed[:5]))

    groups = {}
    for out in leaves:
        groups.setdefault(owner(out), []).append(name_of(out))
    for o, t in sorted(builds.items()):   # a variant's own library and tables, named first in its configuration
        if t in groups and t not in leaf_builds:
            own = [t] + [x for x in sorted(names) if x == t + TABLES_SUFFIX]
            groups[t] = own + [x for x in groups[t] if x not in own]
    candidates = sorted(leaf_builds, key=lambda t: (-len(groups.get(t, [])), t))
    if not candidates:
        return None, 'no build of the library that %s names itself (a library target beside its %s archive): no ' \
            'main configuration to build last' % (ALL_TARGET, TABLES_SUFFIX)
    main = candidates[0]
    if None in groups:
        groups.setdefault(main, []).extend(groups.pop(None))
    order = sorted(t for t in groups if t not in leaf_builds and t is not None) + \
        sorted(t for t in groups if t in leaf_builds and t != main)
    out = [{'configuration': t, 'library': t, 'targets': sorted(set(groups[t]), key=groups[t].index),
            'main': False} for t in order]
    if main in groups:
        out.append({'configuration': main, 'library': main,
                    'targets': sorted(set(groups[main]), key=groups[main].index), 'main': True})
    if not out:
        return None, 'the target %s of %s builds nothing' % (ALL_TARGET, bdir)
    return out, None


def not_current(bdir, paths):
    """The paths among those ninja builds in bdir whose own edge a build would run now: a listed helper the
    program's build does not bring up to date (no dependency of it) is a file another composition built.
    Decided by ninja's dry run through a manifest no edge produces (dry_run_edges), so that the regeneration
    of the build files, which a dry run on a tree that globs its sources always plans, neither hides a stale
    helper nor makes a current one look stale; and per path, its inputs apart (the edges a build of the path
    would run against those a build of all its inputs would run: one more is the path's own edge), so that work
    an order-only input still needs is not taken for the path's. Nothing in bdir is written (edge_inputs reads
    with `ninja -t inputs`)."""
    outputs = ninja_outputs(bdir)
    stale = []
    for p in paths:
        rel = os.path.relpath(p, bdir)
        if not outputs or rel not in outputs:
            continue
        whole = dry_run_edges(bdir, [rel])
        if whole == 0:
            continue
        inputs = edge_inputs(bdir, rel)
        part = None if whole is None or inputs is None else dry_run_edges(bdir, [], inputs) if inputs else 0
        if part is None or whole > part:   # what ninja does not answer counts as stale
            stale.append(rel)
    return stale


def ninja_escape(path):
    return path.replace('$', '$$').replace(' ', '$ ').replace(':', '$:').replace('\n', '$\n')


SEAT_INPUTS = '__build_seat_inputs__'   # the phony target of a dry run over many inputs (dry_run_edges)


def dry_run_edges(bdir, targets, inputs=None):
    """How many edges a build of targets in bdir would run now (ninja -n), or None when ninja fails. The dry run
    reads a manifest of its own, in a temporary directory, that includes bdir's build.ninja and that no edge
    produces: ninja then never plans the regeneration of the build files, which a dry run on a tree with globs
    checked at build time (CMake's CONFIGURE_DEPENDS) always plans and stops at ("Re-checking globbed
    directories...", "Re-running CMake..."), never reaching the targets. The build files are this composition's:
    the build that precedes every hand-over ran the regeneration itself. With inputs, the targets are those paths,
    named by one phony edge of that manifest (a phony edge runs nothing and is not counted), so that no list of
    them, however long, reaches the command line. Nothing in bdir is written."""
    tmp = tempfile.mkdtemp(prefix='seat-dry-')
    try:
        manifest = os.path.join(tmp, 'dry.ninja')
        with open(manifest, 'w') as f:
            f.write('include %s\n' % ninja_escape(os.path.join(os.path.abspath(bdir), 'build.ninja')))
            if inputs is not None:
                f.write('build %s: phony %s\n' % (SEAT_INPUTS, ' '.join(ninja_escape(i) for i in inputs)))
                targets = [SEAT_INPUTS]
        r = subprocess.run(['ninja', '-C', bdir, '-f', manifest, '-n'] + list(targets), capture_output=True,
                           text=True, env=dict(os.environ, NINJA_STATUS='[%f/%t] '))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if r.returncode != 0:
        return None
    if re.search(r'^ninja: no work to do', r.stdout, re.M):
        return 0
    totals = [int(m.group(1)) for m in re.finditer(r'^\[\d+/(\d+)\] ', r.stdout, re.M)]
    return max(totals) if totals else None


def edge_inputs(bdir, target):
    """Every input a build of target needs, its edge's and theirs to the sources (explicit, implicit and order-only;
    `ninja -t inputs`), as the paths stand (-E: ninja quotes a path holding `@` or a space otherwise; -0: one NUL
    after each), or None when ninja does not know it or a path holds a newline (no manifest can name it). A dry run
    of them all plans the edges a build of target plans but target's own. `ninja -t inputs` writes nothing in bdir
    (`ninja -t query` compacts .ninja_log when its compaction is due)."""
    r = subprocess.run(['ninja', '-C', bdir, '-t', 'inputs', '-E', '-0', target], capture_output=True, text=True)
    if r.returncode != 0:
        return None
    found = sorted({p for p in r.stdout.split('\0') if p})
    return None if any('\n' in p for p in found) else found


def compile_commands(bdir):
    """The compile commands of the build directory (ninja -t compdb), [] without build.ninja."""
    if not os.path.exists(os.path.join(bdir, 'build.ninja')):
        return []
    r = subprocess.run(['ninja', '-C', bdir, '-t', 'compdb'], capture_output=True, text=True)
    try:
        return json.loads(r.stdout) if r.returncode == 0 else []
    except ValueError:
        return []


def without_plugin(args):
    return [a for a in args if not a.startswith(('-fplugin=', '-fplugin-arg-'))]


def unit_command(commands, cache, tree, src, obj):
    """(the command, its directory) compiling src as the build does, but to obj with -ftime-trace: without the
    launcher before the compiler, the dependency file, the precompiled header and the rules lint plugin (the
    lint's cost, not the unit's); the library's command where several targets compile src. None when no command
    compiles it."""
    want = os.path.realpath(os.path.join(tree, src))
    found = [e for e in commands if os.path.realpath(os.path.join(e.get('directory', ''), e.get('file', ''))) == want]
    if not found:
        return None
    found.sort(key=lambda e: not (e.get('output') or '').startswith('CMakeFiles/sgcl.dir/'))
    e = found[0]
    return stripped_command(e, cache) + ['-ftime-trace', '-o', obj], e.get('directory') or tree


def stripped_command(e, cache):
    """A compile command of the build directory (an entry of ninja -t compdb) without the launcher before the
    compiler, its dependency file, its output, its precompiled header and the rules lint plugin."""
    args = shlex.split(e['command'])
    # the launcher as the cache names it (a toolchain file's compiler is not in the cache), else the compiler's name
    launcher = [a for a in cache.get('CMAKE_CXX_COMPILER_LAUNCHER', '').split(';') if a]
    cxx = cache.get('CMAKE_CXX_COMPILER', '')
    if launcher and args[:len(launcher)] == launcher:
        start = len(launcher)
    else:
        start = next((k for k, a in enumerate(args)
                      if a == cxx or (cxx and os.path.basename(a) == os.path.basename(cxx))), 0)
    args = args[start:]
    out, k = [], 0
    while k < len(args):
        a = args[k]
        nxt = args[k + 1] if k + 1 < len(args) else ''
        if a == '-Xclang' and nxt in ('-include-pch', '-include') and k + 3 < len(args) and \
                ('cmake_pch' in args[k + 3]):
            k += 4
            continue
        if a in ('-include', '-include-pch') and 'cmake_pch' in nxt:
            k += 2
            continue
        if a in ('-MT', '-MF', '-o'):
            k += 2
            continue
        if a in ('-MD', '-MMD', '-Winvalid-pch', '-fpch-instantiate-templates'):
            k += 1
            continue
        out.append(a)
        k += 1
    return without_plugin(out)


def header_command(cache, tree, tu, obj):
    """A unit of one #include compiled as a program compiles the header: the build directory's compiler and
    flags (CMAKE_CXX_FLAGS and those of its build type, the SDK of CMAKE_OSX_SYSROOT), -std=c++20, the tree's
    root on the include path, -ftime-trace."""
    btype = cache.get('CMAKE_BUILD_TYPE', '').upper()
    flags = shlex.split(cache.get('CMAKE_CXX_FLAGS', '')) + shlex.split(cache.get('CMAKE_CXX_FLAGS_' + btype, ''))
    if cache.get('CMAKE_OSX_SYSROOT') and '-isysroot' not in flags:
        flags += ['-isysroot', cache['CMAKE_OSX_SYSROOT']]
    return [cache.get('CMAKE_CXX_COMPILER', 'c++'), '-std=c++20'] + without_plugin(flags) + \
        ['-I' + tree, '-ftime-trace', '-c', tu, '-o', obj]


def read_trace(path):
    """The frontend and backend seconds of a -ftime-trace file (its "Total Frontend" and "Total Backend")."""
    try:
        with open(path) as f:
            events = json.load(f).get('traceEvents', [])
    except (OSError, ValueError, AttributeError):
        return {'frontend': None, 'backend': None}
    got = {}
    for ev in events:
        if isinstance(ev, dict) and ev.get('name') in ('Total Frontend', 'Total Backend') and 'dur' in ev:
            got[ev['name'].split()[1].lower()] = round(ev['dur'] / 1e6, 3)
    return {'frontend': got.get('frontend'), 'backend': got.get('backend')}


def compile_figure(side):
    if side.get('absent'):
        return 'absent'
    if 'cpu' not in side:
        return 'failed (%s)' % side.get('error', 'the compile failed')
    split = ''
    if side.get('frontend') is not None:
        split = ', frontend %.2f s, backend %.2f s' % (side['frontend'], side.get('backend') or 0.0)
    return '%.2f s CPU%s' % (side['cpu'], split)


def read_cache(bdir):
    cache = {}
    with open(os.path.join(bdir, 'CMakeCache.txt'), errors='replace') as f:
        for line in f:
            m = re.match(r'^([A-Za-z0-9_]+):[A-Z]+=(.*)$', line.rstrip('\n'))
            if m:
                cache[m.group(1)] = m.group(2)
    return cache


def main(argv):
    import argparse
    if '--tree' in argv:
        # the form of DESIGN 1303 to 1316: one checkout for the union of the packages in flight
        print('build_seat: --tree is gone (DESIGN 1322): the seat keeps a directory per package and configuration '
              'under --builds; --repo CHECKOUT names the repository (its main checkout, whose submodules are filled)',
              file=sys.stderr)
        return 2
    for gone in ('--piece-units', '--piece-harnesses'):
        if any(x == gone or x.startswith(gone + '=') for x in argv):
            print('build_seat: %s is gone with the integration request (DESIGN 1343): the build agent builds nothing '
                  'for the gate' % gone, file=sys.stderr)
            return 2
    ap = argparse.ArgumentParser(description='The build seat runner (DESIGN 1303, 1322, 1343).')
    ap.add_argument('--queue', required=True)
    ap.add_argument('--repo', required=True, help='a checkout of the repository, its submodules filled')
    ap.add_argument('--builds', required=True, help='where the build path, the base and the packages\' directories '
                    'lie (on a volume that clones, for copy-on-write directories)')
    ap.add_argument('--tip-ref', default='conservative-stack', help='the tip every composition starts from')
    ap.add_argument('--wrapper', default='', help='the command a build runs under, e.g. "sh .../with_slot.sh"')
    ap.add_argument('--max-jobs', type=int, default=0, help='a cap on the J of every request (0: none)')
    ap.add_argument('--poll', type=float, default=1.0)
    ap.add_argument('--once', action='store_true', help='serve until the queue is empty, then exit')
    ap.add_argument('--keep-hours', type=float, default=24.0,
                    help='an answered request\'s hand-over directory is removed after this many hours')
    ap.add_argument('--min-free-gb', type=int, default=MIN_FREE_GB,
                    help='no directory is made while the volume of --builds has less free space (GB)')
    ap.add_argument('--no-idle-follow', action='store_true',
                    help='the base follows the tip only before a directory is made, not also when the queue is empty')
    a = ap.parse_args(argv)
    if not os.path.exists(os.path.join(a.repo, '.git')):
        print('build_seat: %s is not a checkout of a git repository' % a.repo, file=sys.stderr)
        return 2
    empty = empty_submodules(a.repo)
    if empty:
        # every directory fills its submodules from these (external/googletest): an empty one would give the
        # copies a configure without test targets, which rules_lint refuses (DESIGN 1311, D4 of its review)
        print('build_seat: %s: the submodule(s) %s are empty; fill each before the first start, from the main '
              'checkout, as RULES section 10 says for a worktree: %s' % (
                  a.repo, ', '.join(empty), '; '.join('rsync -a --exclude .git <main checkout>/%s/ %s/' % (
                      p, os.path.join(a.repo, p)) for p in empty)), file=sys.stderr)
        return 2
    make_queue(a.queue)
    os.makedirs(a.builds, exist_ok=True)
    r = Runner(a.queue, a.repo, a.builds, a.tip_ref, shlex.split(a.wrapper), a.max_jobs, a.poll, a.keep_hours,
               a.min_free_gb, not a.no_idle_follow)
    r.lock()
    signal.signal(signal.SIGTERM, lambda *a: STOP.append(1))
    signal.signal(signal.SIGINT, lambda *a: STOP.append(1))
    meter_tmp = r.meter + '.tmp'
    with open(meter_tmp, 'w') as f:
        f.write(METER_SOURCE)
    os.replace(meter_tmp, r.meter)
    r.probe_copy()
    r.recover()
    r.serve_forever(a.once)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
