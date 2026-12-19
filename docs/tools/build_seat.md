# The build seat

`tools/build_seat.py` is the one place where the packages in flight are built. A runner serves a queue of requests one
at a time, in the order they arrive, a request the coordinator gives with `--priority` before the others; an agent asks
it with `tools/build_request.py` (DESIGN 1302, 1303, 1308, 1311, 1322, 1339, 1343, 1373). A request carries files, not a
commit: the files the agent's worktree changed, added or removed against the package's base, committed or not, as they
stood when the request was made. The seat keeps a directory for every package and configuration, made from its base, a
build of the tip of `conservative-stack`, by the volume's copy-on-write at the package's first request of that
configuration. Every build runs under one build path: for a request the package's directory is renamed to it, the
request's files are laid over the directory's tip, it is built, and the directory gets its name back. A directory
compiles what its own package changed since its last request, never another package's files; the package's other
compositions (a measurement's side A, the old code, a compile time's tip alone) are built in directories of their own
beside it, so none of them leaves it a unit to compile again; nothing is committed or merged. The seat builds; the agent
runs: a program a request names is handed over whole, with the helpers it starts and a copy of the tree it was built
from, in a directory of that request, and the agent runs it there, as often and with whatever filters it needs, without
a place in the queue.

## What the seat serves today

| Request | What the seat does | What the agent then runs |
|---|---|---|
| `--target T` | builds the targets in the package's directory | nothing |
| `--target all` | builds every target of the build directory in pieces, one configuration of the library at a time, each a request of its own in the queue, the main configuration last; one answer | nothing |
| `--hand P` | builds the program `P` and hands it over whole | `P` with its filters, by the command the answer prints |
| `--old-code P` | builds the package's test files over the directory's tip alone, or with `--old-revision R` over it with the files of `R` (`old_P`), in the package's old directory, and `P` of the package's composition (`new_P`), each with its own helpers and tree | both, and writes the `OLDCODE:` line from what they print |
| `--measure P` | builds `P` on the directory's tip alone in the package's tip directory (`A_P`), or hands over the copy kept there by an earlier measurement, and with the package's files in its own (`B_P`), names of one length in one directory | the A/B by RULES section 8 |
| `--measure P --measure-file PATH` | the same, with the package's benchmark sources `PATH` (files of the set under `benchmarks/`) laid over side A too | the same |
| `--fuzz HARNESS` | builds the harness through `tests/fuzz/run.sh`'s own build step in the package's directory | `SGCL_FUZZ_BINARY=<copy> sh tests/fuzz/run.sh HARNESS SECONDS` in its own checkout, and writes the `FUZZ:` line |
| `--probe FILE.cpp` | compiles one source against the package's library and hands the program over | the program |
| `--pages PAGE` | builds the library and its tables (`sgcl`, `sgcl_tables`), nothing else, and runs `tools/run_blocks.py` over the pages | reads the answer |
| `--check rules_lint` | configures, then runs the package's own `tools/rules_lint.py` over the whole tree in the merge gate's form, with the seat's memo | reads the answer: what the gate would refuse (a new finding, a mark with no finding), the package's files first, the full output |
| `--check coro_stack_spill` | builds the library, then runs the package's own `tools/coro_stack_spill.py` over the library's objects of the composition | the same |
| `--check include_cleaner` | configures, then runs the package's own `tools/include_cleaner.py --check --changed <tip> --build <its build directory>` | the same |
| `--check layout_asserts` | configures, then runs the package's own `tools/layout_asserts.py <tree> --check` with the compiler and flags of the ctest `layout_asserts_check`; out of date, regenerates the asserts beside the directory and hands the difference over as a patch | reads the answer; lays the patch in its worktree (`git apply`) and asks again |
| `--check gcc_check` | configures, then runs the package's own `tools/gcc_check.py` over every public header, with the seat's memo | reads the answer |
| `--check header_budget` | configures, then runs the package's own `tools/header_budget.py --report` over the headers the change reaches, with the compiler of the ctest `header_budget` | reads the rows; raises a row of its own table where the change needs it |
| `--check inline_audit` | configures, then runs the package's own `tools/inline_audit.py` over each header of `sgcl/` the change changes | reads the bodies the answer names and the lists |
| `--compile-time FILE` | compiles a header or a unit with `-ftime-trace` on the directory's tip alone and with the package's files, twice each, in one series, in the package's aside directory | writes the `COMPILE:` line the answer gives |
| `--ctest NAME` | builds what a ctest entry of the composition names (a program, objects, the files an install copies) and runs the entry in the package's build directory | reads the status and the output's tail |
| `--revision R --file PATH=FILE` | a reviewer's probe: the set of the package's branch `R` with the reviewer's own files laid over it, built in a probe directory made from the package's and removed after it; its answer is marked a probe's | the programs it handed over |
| `--remake` | the coordinator's, with a build of the package's own files: the package's directories of the request's configuration, every kind, removed, and its own made again from the base, which follows the tip first | what the build hands over |
| `--drop` | removes what the package owns: its directories of every configuration and kind, its hand-over directories and the payloads of its answered requests, after the requests ahead of it in the queue | nothing |
| `--withdraw ID` | the client alone: removes a request of the asking package still waiting in `incoming/`, answered `withdrawn` with nothing done; one in flight or answered, or another package's, is refused with its state (the coordinator may withdraw any waiting request) | nothing |
| `--hold --cap S` | the coordinator's: no build starts until `--release ID` or until the cap passes; it runs nothing | the merge gate |
| `--priority` | the coordinator's, with a build or a drop: served before every request that waits without it | what the build hands over |

The seat can still run some things itself where that costs nothing to keep: a test program by filter (`--test
P:FILTER`), the programs of pages under `docs/` (`--pages`), the A/B cases (`--measure P --case NAME=ARGS --field
NAME`) and the old-code verdict (`--old-code-run`). A request that names nothing to build or run is refused: the seat
never builds every target unasked. The build agent makes no merge and builds nothing for the gate: `--integration` and
`--phase` are refused by the client, an `integration` request by the runner, and the runner's `--piece-units` and
`--piece-harnesses` at its start, each with a word of why (DESIGN 1343; the gate's own copy is DESIGN 1341's).

The gate decides from an answer whether it built exactly the branch it merges, and whether its checks passed:

```sh
python3 -I tools/build_request.py --queue QUEUE --verify ANSWER COMMIT --at-tip --checks
```

`ANSWER` is a request's id, read from the queue's `results/`, or an answer file when it holds a path separator or ends
in `.json` (an id is never read as a file of that name in the working directory). The tree the answer laid,
`composition.tree`, must be the tree `git merge-tree --write-tree` makes of the answer's tip and `COMMIT`, submodule
pointers included: one equality, which holds also where the package and the tip changed a file alike. The tree is read
from the seat's own object store, which the answer names (`composition.objects`). A reviewer's probe's answer is never
the package's. With `--at-tip` the answer's tip must also be the tip of `conservative-stack` now: a directory does not
follow the tip, so the gate asks with `--remake` (below). With `--checks` the answer must also be the gate's: its
outcome ok, no run that built another composition beside the package's (the old code, a measurement's side A, a
compile time's tip alone), and the steps `check rules_lint`, `check coro_stack_spill` and `check include_cleaner`
present and ok. Status 0 when all holds; 1 when not, each difference named on a line of its own (`differs: PATH`, a
blob, mode or removal that is not the commit's; `missing: PATH`; `too many: PATH`; a commit that does not merge onto
the answer's tip without a conflict; a tip that moved; a probe's answer; an outcome that is not ok; a check missing or
failed); 2 for an answer or a commit that does not read. `--verify` trusts the answer file as it is written: the
queue's directories are every agent's to write, as the hold is (below).

The gate's drop after a merge is a request like any other: it is served after the request in flight and every
request ahead of it in the queue (each bounded by its caps), and takes about a second itself. The gate states its
wait: `--branch B --drop --wait S` waits up to `S` seconds (900 without `--wait`) and answers 0 when the drop is done, 1
when it failed (a directory not removed, named in the answer), 2 when it was refused, and 3 when the wait ended first,
the drop still queued (`--wait-id ID` waits for it again). `--branch B --drop --no-wait` only queues it: its status 0
says the drop was queued, not that it was done.

## What a package still builds itself

Nothing of the library and nothing that starts a compiler: what a package's worktree held a build directory for is
served above, the merge gate's three checks of a configured tree (`rules_lint`, which configures a compile database of
its own, `coro_stack_spill`, `include_cleaner --changed`), the `COMPILE:` line, and the ctest entries that are no test
program (`install_check`, `shared_exports`, the `abi_mix_*` cases); so are the four tools that start a compiler over the
tree's headers without a build directory (`tools/layout_asserts.py`, `tools/gcc_check.py`, `tools/header_budget.py`,
`tools/inline_audit.py`: "The author's checks", below), which RULES section 8 gives the seat with every run of a
compiler (DESIGN 1365). What is left:

- The Go side of a measurement: `go build` of a program under `benchmarks/go/`, run beside the handed-over `A_P` and
  `B_P`. The seat builds with CMake and has no form for a Go program; one costs seconds and compiles nothing of the
  library.
- What reads the tree and starts no compiler: the lints of text (`tools/lint_handles.py`, `tools/lint_std_hash.py`,
  `tools/lint_sim.py`, `tools/lint_docs.py`, `tools/lint_public_text.py`, `tools/lint_rules_grep.py`) and the tools'
  script tests that start none, which run a script from the source (`--ctest NAME` runs one in the seat, where its
  entry is registered; a tool's test that compiles is run so and never in a worktree).

## The three forms

The seat has had three forms. The figures are of the real tree in `agent-release` at `-j 12` (8 for the per-preset
form), each under the load there was; a unit is one compile.

| Case | A copy per package (DESIGN 1322) | A copy per preset (DESIGN 1335) | A directory per package and configuration (DESIGN 1343) |
|---|---|---|---|
| A package's first request | its own copy made and the library and its programs built from nothing: 792 units, 109 s | the files of the request before put back, its own laid: the units of both packages' files, 89 to 232 units, 55 to 187 s | its directory cloned from the base, built at the tip: the units of its own files only, 98 and 84 units, 82 and 84 s, after a clone of 6 to 9 s |
| A request after another package's | nothing of the other's: 0 units | the units of both packages' files again | nothing of the other's: 0 units, 1.2 s a request |
| The same package again | what its agent changed since: 0 units, 0.3 to 0.7 s | the same | the same: 0 units, 1.1 s |
| The tip moves | every package's next request lays the new tip: the units the tip changed, per package | every request lays the new tip | no directory follows; the base follows once per configuration when the queue is empty: after a merge of 43 files, 98 units, 114 s, once for all packages |
| A package merged the tip | laid in its copy | laid in the preset's copy | refused until the coordinator's remake: the clone again (9 s) and 1 unit, 28 s in all |
| A debug program's copy | its debug map reads its copy's objects until the package's next build | until the preset's next build, of any package | its debug information packed beside it at the hand-over |
| Disk per package and configuration | a tree and a build directory, about 655 MB | none of its own (one copy per preset) | the blocks a clone writes, 24 to 298 MB written by its builds (`du` counts 723 to 833 MB, the base's blocks again) |

## How it works

### The set

The client makes the set in the worktree it is run from. The package's base is the merge base of the worktree's `HEAD`
with the tip (`git merge-base HEAD conservative-stack`); the set is every file `git diff --name-only <base>` names
(changed, added or removed since the base, committed or not) and every untracked file `git ls-files --others
--exclude-standard` names: a file the agent left in its worktree and did not ignore enters it (`.gitignore` keeps
`__pycache__/` and `.DS_Store` out). Ignored files never enter it (build directories, `build-fuzz/`), nor a file whose
content equals the base's (one touched and put back). The client refuses, by name and with nothing sent: a set that
moves a submodule pointer (the seat fills a directory's submodules from its checkout and builds no submodule change;
the coordinator moves one on the tip); a file name holding a control character or a `.git` component; a request made
while a merge is in progress and not committed (the base moves only with the committed merge: commit it, then ask).
The client writes the content of each file as a git blob into the request's payload, `<queue>/payload/<id>/objects`
(`git hash-object -w --stdin-paths` with `GIT_OBJECT_DIRECTORY` set, each path C-quoted, so that a name beginning with
`"` is that file's: the blob `git add` would make, its filters applied), so an edit after the request reaches nothing
of it; the request names the base and per file its path, mode and blob, or that it is removed. A set larger than 256
MB, the files `--file` lays counted with it, is refused with its five largest files named (a core dump, a trace left
in the worktree), before any of them is written. The client prints the count of files, of removals and the names of
those not committed.

Three other sources of a set: `--revision R` takes the difference of a committed revision against its merge base with
the tip (a reviewer, who has no worktree of the branch, gives the branch's name: the branch as committed, never its
worktree's uncommitted files); `--file PATH=FILE` lays a file from anywhere at `PATH` over the set (a reviewer's
changed file in its own directory, `FILE` read from the working directory when it is relative); a request with either
is a reviewer's probe (below). A request made in a checkout of the tip's own branch carries an empty set: the tip as
committed, nothing of what that checkout holds uncommitted (its notes and caches are no package's files).

The runner copies the blobs into its own object store, `<builds>/git` (a bare repository whose alternates name the
repository's objects; each blob must come out under the id the request names), and removes the payload once the
request is answered; a payload whose request never arrived is removed after an hour. Nothing is written into the
repository.

### The base and the directories

Everything the runner holds lies under `--builds`:

| Path | What it is |
|---|---|
| `bp/` | the build path: every build of the seat runs here, so that every path a compiler, CMake, ninja or a debug map writes down is the same whatever directory is built; held only by a request or a follow of the base |
| `bp.owner` | while a directory is under the build path: its own name, the request, and every process group the request's runs started |
| `base/` | the base: `tree/`, the tip as committed, with `build/<preset>/` for every configuration a package asked for and `state.json` (its tip; per configuration the tip it was last built at whole, its targets, the targets asked for that the tip lacked, and its last follow when that one failed, was stopped or was given up) |
| `base.making/` | the base while it is made from nothing, renamed to `base/` once its tree is written; a start removes one a dead runner left |
| `dirs/<package>/<preset>/<kind>/` | a directory: `tree/`, `build/<preset>/` and `state.json`, `<package>` the branch with every character but a letter, a digit and `._-` written `_`, at most 60 of them (a branch whose name meets another's there is refused while the other's directory stands, and a drop removes only the dropped branch's); the kind `package`, `tip`, `old`, `aside` or `probe` (the table below) |
| `git/` | the seat's object store: the compositions' trees and the requests' blobs |
| `rules-lint-src/<tree id>/` | the tip's `tools/rules_lint`, from which the plugin is built |

A directory's tree is a plain directory with a git directory of its own (`git init`, its objects the store's and the
repository's by alternates, its `HEAD` the tip it holds), never a worktree of the repository: the repository's
worktree list holds none of it, and nothing of the seat is pruned with it. Its submodules are filled from the
repository's checkout without their `.git`, as RULES section 10 fills a worktree's.

The base is made at the first request of any package, under the build path: its tree written from the tip, each
configuration's build directory configured and built in place there with the library (`sgcl`) and the targets the
request that makes the directory names that the tip's build graph has, as ninja lists them after the configure, never
`all` (DESIGN 1525): a target only a package's files add (a new test program) is no target of the base, and the answer
names it among the follow's `absent`. A package's directory of a configuration is made from the base when the package
first asks for that configuration: the base's tree and that configuration's build directory alone, copied by the
volume's copy-on-write (`cp -c` on APFS, `cp --reflink=always` on Linux), times and modes kept, so that the copy renamed
to the build path finds every object up to date and configures nothing. The runner probes at its start whether the
volume of `--builds` clones and says so in its log; where it does not, a directory is a full copy. A configuration is
never copied into a directory that exists: its objects, newer than the package's files laid there before, would hide
them from ninja. No directory is made while the volume has less than `--min-free-gb` free (20 GB by default): the
request is refused with a line that names the free space and the drop.

A package has up to five kinds of directory per configuration, each laid with one kind of composition alone, so that a
build in it compiles only what that kind changed since its last build there (DESIGN 1373):

| Kind | Made from | Laid with | Kept until | Removed by | Disk |
|---|---|---|---|---|---|
| `package` | the base, at the package's first request of the configuration | the package's composition: its set over its tip | the package's drop or remake | `--drop`, `--remake` | the blocks its builds write: 24 to 298 MB on the real tree ("Figures") |
| `tip` | the base, at the package's first `--measure` (the package's directory where the base holds no build of the configuration) | the tip alone, with the benchmark sources `--measure-file` names | the package's drop or remake; made again when its tip is no longer the package's | `--drop`, `--remake` | the blocks side A's builds write: 2 MB on the real tree where the base stood at the package's tip, 209 MB where it was made from the package's directory; `kept/`, which `du` counts at 299 MB (the tree copy and the program), is clones of the hand-over's files, whose blocks the directory's tree and build hold too |
| `old` | the base, at the package's first `--old-code` (the same exception) | old-code compositions alone: the package's test files over the tip, or over the files of `--old-revision` | the same | `--drop`, `--remake` | the blocks the old code's builds write: 119 MB on the real tree, 329 MB where it was made from the package's directory |
| `aside` | the package's directory, at its first `--compile-time` | a compile time's two sides in turn: the tip alone, then the package's composition | the same | `--drop`, `--remake` | what the compiles write: a clone of the package's directory, little of its own |
| `probe` | the package's directory, for a reviewer's probe | the branch's committed set with the reviewer's files | the end of its request | the request itself | none after its request |

The `tip` and `old` directories are made from the base, not from the package's directory: they build the tip's code,
which the base holds built at that tip or past it, while the package's directory holds the package's files, every one
of which a first build there compiles again. On the tiny project of the test, a first old-code check compiled 2 units
in a directory made from the base against 5 in one made from the package's (case 98c); on the real tree 50 against
84, and a first side A 0 against 39 ("Figures"). A directory made from
the base at a newer tip than the package's is laid at the package's tip by its first lay, which writes and compiles the
files that differ. Every directory but the base takes the tip of the package's directory; one whose recorded tip is not
the package's is made again before it is used.

The tip directory keeps the programs it built. A program of side A, once handed over, is kept under `kept/` of the
tip directory: `kept/<key>/` holds the copy, its packed debug information and its helpers as the hand-over holds them,
`kept.json` (written last) names what it was built from, and `kept/tree-<tree>/` holds the tree it was built from,
shared by the programs of one tree. The key is a hash of the directory's tip, the configuration, the program and the
path and blob of every `--measure-file` file: a later measurement of the same key hands the kept copy over, cloned,
without laying, configuring or compiling anything (the answer's side A step says `kept`); one of another key builds and
keeps its program in place of the program's kept one, one kept program per program. Each entry is made under a
`.making-` name and renamed whole; a start removes one a dead runner left, with a line that names it.

The base follows the tip lazily, per configuration: before a directory of that configuration is made from it, and when
the queue is empty and the tip has moved (`--no-idle-follow` keeps only the first). Its tree is laid at the new tip
once; each configuration's build directory is then built at that tip, with the library and the targets the request at
hand names, each where the tip has it, the next time that configuration is followed. Nothing one request asked for
shapes another's work: what the base built at a tip is recorded only so that a second request of the same targets at
that tip waits for no follow, and a follow to a new tip asks the library and the request's own targets alone, never what
an earlier request named (one that named `all` built every program of every variant again at each follow before DESIGN
1525). The build keeps going past a failure (`ninja -k 0`), so that the base holds whatever of the tip builds. A
configuration is recorded built at the tip only when its follow's build ended ok; a follow that failed (a tip that does
not build in that configuration), was stopped (the runner ended) or was given up is recorded as the configuration's last
follow and tried again at the next directory made of that configuration and at the next empty queue, a failed one at an
empty queue only once the tip has moved (it would build the same failure again). A follow of an empty queue is given up
at once when a request arrives (its build stopped, its process group ended), the request is served, and the follow goes
on at the next empty queue from what ninja had built. A follow is the seat's work, never the request's: the request
waits for it, and its answer carries it as a step of its own (`follow`) that its outcome does not count. A directory
made after a failed follow is made from the base as it stands (the answer's `directory_made` says `base_built` false,
and a note names the failure); its first build compiles what the base lacks. A stop during the follow makes no
directory: the request goes back to the queue.

A directory does not follow the tip: other packages' merges change nothing in it, so its build compiles what its own
package changed and nothing else. The tip of every request is its directory's, the tip the directory was made at; an
answer names the tip of `conservative-stack` when the two differ. A request whose base is not in the directory's tip
(the package merged `conservative-stack` since its directory was made: its files are counted against another base) is
refused, naming both tips and the remake. The coordinator's remake (`--remake`, behind
`SGCL_BUILD_SEAT_COORDINATOR=1`) removes the package's directories of the request's configuration, every kind (its
`tip` directory with the programs it kept, its `old`, `aside` and a probe's), and makes the package's own again from
the base, followed to the tip first; the others are made again by the next request that needs them. The merge gate
asks so at its step 5b, so that its answer is at the tip. A request of the tip's own branch remakes its directory by
itself.

A drop removes every directory of the package, of every configuration and kind, with its hand-over directories and
the payloads of its answered requests; the base stays.

What a later request trusts by its existence is removed by the runner's one remover: a package's directory of any
kind, a kept program or kept tree, and the base. The remover refuses a path whose parent does not resolve to
`--builds` or below it; it renames the directory to `.removing-<its name>` beside it, one atomic step, and only then
removes it, so that a runner killed while removing never leaves a half directory under its own name, where the next
request would take it for whole (a tip directory at the same tip, a kept tree a later side A hands over). A start
finishes every removal it finds under such a name (below). The rest is removed directly, none of it read again by
its existence: the base's making (`base.making/`, which a start removes whole), the former forms' directories, a
copy that failed, a debug information packed again, a build directory's `tests/helpers/` before a configure, what a
run left in a directory (`copy_put_back`), and the hand-over and payload directories under the queue.

### The build path

A request renames the package's directory to the build path, writing its owner file first: the directory's own name,
the request, and then each process group a run starts (every run is a session of its own). Before the directory gets
its name back every recorded group is ended (SIGTERM, then SIGKILL) and waited for, so that nothing of the request
writes into the directory under another name afterwards. A runner started on a held build path ends the recorded
groups (a group whose leader's id another program took since is left alone: the group's start time is compared),
removes a stale `index.lock` or `HEAD.lock` a killed git left, finishes a lay left half done (`git read-tree --reset
-u` to the tree the directory's `state.json` says it was laying), and renames the directory back by the name the
owner file and the directory's `state.json` both give. Names that disagree, or a directory of that name already
present, stop the runner with status 4 and a line: the coordinator renames it back or removes it; nothing is guessed.
A removal a dead runner left half done, under its `.removing-` name (above) under `--builds`, under a configuration's
directory of a package or under a tip directory's `kept/`, is finished at the start, first, with a line that names it
and its size. Then a directory whose making a dead runner left half done (its `state.json`, written last, missing),
a kept program still under its `.making-` name, the base's making (`base.making/`) and a probe a dead runner did not
remove are removed.

### The composition

A file of the set that the directory's tip changed since the base, the set's content not the tip's, refuses the
request by name, before anything is built: laid over the tip, it would take the tip's change out without a word. The
agent merges `conservative-stack` into its worktree, commits the merge and asks the coordinator for the remake; a file
whose content equals the tip's takes nothing out and is laid. The fix round's revision of `--old-revision` meets the
same rule against its own base.

One file is merged instead (DESIGN 1525, the owner's word of 2026-11-21): `DESIGN.md`, the decisions log, whose entries
every package and the tip append to, and which no build reads. Where the set changes it and the tip changed it since the
base too, the seat merges the three in its store (`git merge-file` over the base's blob, the tip's and the set's, as
`git merge-tree` merges a file at the gate) and lays the merge; the request goes on, the answer's `merged` names the
file, its mode and the merge's blob, and a note says so (a request for `all` carries both once, from its pieces). The
mode follows git's merge too: a mode changed on one side is taken. What git counts as a conflict still refuses the
request by name: changes of the same lines on both sides (`DESIGN.md (merged with the tip's and refused: 1 conflicting
hunk(s))`), a removal on one side against a change on the other, modes changed on both sides to different modes. The
list is closed and holds that one name; every other file refuses as above, and `--verify` is as it was: the merged tree
is the one `git merge-tree` makes of the tip and the package's commit. No build, check or test reads the file: the
tests of compress that measured sizes on it (beside the reference libraries of `brotli`, `bzip2` and `zstd`) read a
fixed sample of their own, `tests/compress/data/`.

The composition is a git tree: the directory's tip's, with the set's files in place and its removed files taken out,
made through a temporary index in the store (`git read-tree`, `git update-index`, `git write-tree`): no commit, no
merge. The directory moves from the composition it holds to the request's by one command,
`git read-tree -m -u <the tree its index holds> <the composition>`,
which writes only the files whose content differs: a file already as the request needs it keeps its modification
time and inode, so nothing is rebuilt for it. Its `HEAD` is then pointed at the tip. The tree being laid is written down
first, so that a lay a dead runner left half done is finished at the next start. The first lay of a directory refreshes
its index (`git update-index -q --refresh`): a copy's index carries its origin's stat data, inodes and change times that
no longer match, and `read-tree -m -u` would refuse every file as "not uptodate".

Only the seat's own runs write in a directory: a ctest entry, a test program, a page's program, a tool's output. What
they leave is not the package's and must neither stop the next request nor be built by it (a test source written
under `tests/` would be globbed into the test program at the next configure). Before a request lays its files, the
directory is put back as the seat last laid it, in this order: every untracked path git does not ignore is removed (a
directory whole, one a run left without write permission too; a link unlinked, never followed), with the directories
that leaves empty; then every tracked file that still differs from the index is written again from it (`git
checkout-index -f -u`). In that order a tracked directory a run replaced by a file or a link comes back whole. Each
path is named in the answer's `copy_put_back` and a note; ignored files stay (the fuzz library's `build-fuzz/`, the
sgcl tree's `__pycache__/`).

A reviewer's probe (`--revision R` with `--file PATH=FILE`, DESIGN 1329) is built in a probe directory made from the
package's for the request and removed after it: the package's committed files with the reviewer's laid over them. The
package's own directory is not touched, so the author's next request compiles nothing for the probe, after a probe
that built, one whose build failed and one a dead runner left. The probe's answer, and its hand-over directory's
`handover.json`, are marked `review_probe`, and `--verify` never takes it for the package's.

A measurement's side A is built in the package's tip directory, the old code in its old directory and a compile
time's two sides in its aside directory, in that order, before the request's own composition in its own directory:
each compiles what differs from what its directory last held, which is a composition of its own kind, and the
package's own directory is laid with the package's composition alone, so it compiles 0 units after any of them (a
test holds it, case 90). The side A of a request lays the tip alone, with the `--measure-file` files: a measurement of
a package that changes a header compiles at its first side A what the base lacks at the package's tip and, at its
next, nothing; the old code compiles at a second check only the test files that changed since the first. The answer's
`composition` names each other composition with its directory and tree (`tip_side`, `old_side`, `aside`), and
`directories_made` each directory the request made, from where and at which tip.

The answer's `composition` names the tip, the tip of `conservative-stack` now, the base, the package, the directory,
the composition's tree, the store that holds it, the source of the set and per file its path with its mode and blob,
or `removed`; `directory_made` says when the request made the directory and how long the copy took, `remade` what a
remake removed. `<queue>/held.json`, rewritten after every request, names the build path and its owner, the base with
its configurations and per directory its package, configuration, kind, tip, what it holds and its last request;
`--list` prints them with the sizes `du` counts (a clone counts whole: the blocks it shares with the base are counted
again) and per package its hand-over directories; `--status` the same without sizes, and the requests in flight and
waiting.

The first start of a runner of this form removes the directories of the former forms, `<builds>/packages/`,
`presets/`, `integration/` and `scratch/`, each named with its size in the runner's log, and their worktree entries by
name.

### The build

Every build loads the rules lint plugin built from the directory's tip's `tools/rules_lint`, never from a package's:
the seat exports that directory of the tip with `git archive` under `<builds>/rules-lint-src/<its tree id>`, and that
copy's own `build.sh --plugin` builds the plugin into its cache, `$TMPDIR/sgcl-rules-lint/`, named by the hash of its
sources. The build directory is configured with `SGCL_RULES_LINT_PLUGIN_PATH` naming it, the CMake option the tree
reads in place of building its own plugin. A package that changes the lint therefore changes no unit's command line;
the plugin, and with it every unit, changes only when the tip's `tools/rules_lint` changes, and the base's build
directory is then configured again once, when it follows. The answer names the plugin's source (the tip and the tree
id of its `tools/rules_lint`). What this does not catch: a lint package's own plugin is never loaded by the seat's
builds; it is exercised only by its own lint test (`rules_lint_test`), and the library meets its new checks first in
the gate's build after the merge.

A build directory is configured when it does not exist (with `-DSGCL_TEST_SEAT_GUARD=ON`, below), configured again
from scratch (`--fresh`) when its preset's definition changes, and re-configured when the set of tracked files changes
(the tree globs its test sources when it configures, so a new test file would otherwise be in no target), when a build
file changed (a `CMakeLists.txt` or a `*.cmake` file) or when the tip's plugin changed. The build builds the targets
the request names and those its runs need, never every target: `--pages` the library and its tables, `--fuzz` alone
nothing of the build directory, a check, a compile time or a ctest entry whose command names nothing ninja builds the
configure alone. Every compile and link goes through a launcher that records the compiler's or linker's CPU time; a
build step's answer gives the units compiled, the compilers' user and sys seconds, the links, the whole build's CPU
and the load before and after; a follow of the base is a step of its own (`follow`), with the same figures, which the
request's outcome does not count. The fuzz
harness's library build in `build-fuzz/lib` of the directory goes through the same launcher when the seat configures
that directory first; the harness's own two compiles by `run.sh` are not counted.

A failed build fails the request, names the runs it left undone in `not_run` and leaves the package's directory at
that composition; its next request lays its files again, and no other package's build meets it.

### A request for all

The queue holds single requests, each of one configuration (DESIGN 1524). `all` names every target of the build
directory, the library built several times over in variants (the simulation's, the ones of other settings) with each
variant's test programs: on the real tree one request that held the seat for many minutes, with every other package's
request behind it. A request whose targets name `all` is therefore served in pieces. The seat lays and configures its
composition in the package's directory, as for any request, and reads the configurations from the build graph (`ninja
-t graph all`, which reads the build files and writes nothing): every build of the library the graph links, a target
`NAME` beside its `NAME_tables`, as `sgcl_add_library` makes each build of `sgcl`, with every output of `all` that links
it; what links no build (a tool, googletest, a custom target of `all` and the files it makes, named by the custom
target) goes with the main configuration, the build of the library that `all` names itself and most outputs link. The
variants (the builds `all` reaches only through the programs that link them) come first, by name, then the other builds
that `all` names itself, by name, the main configuration last. Nothing in the tool lists them: a variant the tree gains
or loses is read from the graph at the next request. A graph with no build of the library that `all` names itself, or
with an output of `all` that no target names, is refused at the split with that reason, before any piece.

The request leaves `active/` for a record of its own, `split/<id>.json`, and its first piece is queued: a request of its
own in `incoming/`, its id the time it was queued, naming that configuration's targets and `"piece"` (which request it
is a piece of, its index, the count, the configuration, whether it is the last); the last piece names also the request's
other targets, its hand-overs and its runs, which the main configuration's build serves. The next piece is queued once
the one before it is answered ok. No piece carries the request's `--priority`, which brings the split alone forward: a
request of another package that arrives while a piece is served waits behind that piece alone and is served before the
next one. The split itself is a step of the queue too, served in turn: it lays and configures the composition and reads
the graph, 4.9 s on the trial with a configure and 1.0 s with none, and on a package's first request makes its directory
first. After the last piece the seat counts the edges a dry run of `all` would still run in the directory, the step
`nothing of all left`, which fails when it is not 0 (a custom target's own output, which CMake runs at every build, is
left out once the main configuration built it). Another request of the same package served between the pieces lays its
own files in the directory, and the next piece lays the request's back with new times, so the earlier pieces' objects
are older than their sources: the step then fails and its reason names that request (or a remake of the directory) and
asks for `all` again. At a piece that fails the pieces after it are cancelled, never queued, and the request is answered
at once, `not_run` naming the runs and hand-overs that went with a cancelled main configuration.

The agent that asked for `all` waits as for any request and gets one answer, under its request's id: its outcome (ok,
failed, or withdrawn), a reason naming what was built, what failed and what was cancelled, `split` (the configurations,
`built`, `failed`, `cancelled`), `pieces` (each piece's request, configuration, outcome, when it was queued, started and
answered, and its units), and every piece's steps marked with its configuration. The client prints it so:

```text
  all in 3 configuration(s), the main one last: built sgcl_log1, sgcl_sim; failed sgcl; cancelled none
    sgcl_log1: ok, request ID1, waited 0 s, 412 units
    sgcl_sim: ok, request ID2, waited 35 s, 398 units
    sgcl: failed, request ID3, waited 0 s, 17 units
```

(`ID1` to `ID3` stand for the pieces' ids; the second waited for another package's request.)

`--status` lists each split request with the piece it waits on. A split request is withdrawn by withdrawing its piece
that waits (`--withdraw` of the request's own id refuses with its state and names that piece); the client renames the
piece into `done/` first, which the runner's own rename cannot also win, and answers it after: a piece found in `done/`
without its answer is never queued again, and one whose client died between the two is answered withdrawn by the seat
after 60 s. A drop of the package answers it withdrawn and removes the piece. A reviewer's probe naming `all` is refused
(a probe's directory lives for its request alone, and a split outlives the request); a request file that sets `"piece"`
itself is refused by the client.

### The hand-over

A program is handed over whole into `<queue>/handover/<request id>/`, as clones of the files where the file system
makes them (APFS on macOS, a reflink on Linux), which cost no disk until a side changes, plain copies elsewhere. No
later request writes that directory, while the build path holds another package's directory between this package's
requests, so a path into the build path is never a result. The hand-over holds:

- the program, under the name the request gives it;
- its helpers in `helpers/`: the programs, plugins and directories it starts or loads by their place in the build
  directory, as the build files list them for it in `<build>/tests/helpers/<program>.txt` (the function
  `sgcl_test_helpers` of `tests/CMakeLists.txt`, called where a test program is given a helper's path), and the
  libraries of the build directory any of them links, whose run paths the copy points at `helpers/` before it is
  signed again;
- a copy of the tree it was built from, `tree/`, without its `.git` and the top-level entries git ignores
  (`build-fuzz/`);
- on macOS, for a program or helper whose debug map names objects of the build directory, its debug information,
  `<copy>.dSYM` (below).

The two sides of an A/B and the old-code program come from other compositions and get their own, `A-helpers/` and
`A-tree/`, `old-helpers/` and `old-tree/`: `old_P` starts the helpers of the old code. A side A the tip directory kept
is handed over the same way, cloned from `kept/`: its copy, its packed dSYM and its helpers, and the tree it was built
from as `A-tree/`; its command is made for this hand-over, and its entry in the answer says `kept` and from which
request. The copy was relinked at its first hand-over to its helpers by a path relative to itself
(`@loader_path/A-helpers`); the tip directory keeps it with its helpers beside it, where nothing runs it, and puts both
back at the hand-over's names (`A_P`, `A-helpers/`), where that path holds. The answer's `compositions` names the tree
each was built from. The seat reads every path into the build directory that the program or a helper has compiled in, in
what the image loads: the strings of its symbol table (a Mach-O file's string table, where it lies whole inside the
`__LINKEDIT` segment, as the linker puts it; an ELF file's sections that are not loaded, `.debug_*`, `.symtab`,
`.strtab`) are left out, since a debug map there names what the program was built from, not what it opens by its path. A
Mach-O string table anywhere else, or load commands that do not read, leave nothing out: the whole file is read. A path
in the rest that is none of these, a helper its build files do not list, refuses the whole hand-over, which is never
given half, whatever its form (an object under `CMakeFiles/` too).

A program built with debug information on macOS keeps its DWARF in its objects: its debug map names them, the members
of the static libraries it was linked from (`libsgcl.a(ip.cpp.o)`) and the directories of its sources, all under the
build path, which holds another package's directory once the request has ended. The hand-over therefore packs the
debug information beside each copy whose debug map names an object of the build directory: the build's own dSYM where
the build files made one, else `dsymutil` over the objects as they lie at the hand-over, into `<copy>.dSYM`, its
DWARF file named after the copy, where a reader looks for it. A `dsymutil` that cannot read every object of the map
(an object gone, one whose time is not the map's) refuses the hand-over: such a dSYM would carry the program's UUID
without its lines, and every reader that finds it takes it before the map. The answer gives per program `debug_info`:
what was packed (the copy, the dSYM, the objects of its map, whether the build's or `dsymutil`'s) and the seconds it
took. The copies of another composition in the same request, `A_P` and `old_P`, are packed at their own hand-over,
before the request builds the package's composition. A reader that symbolicates by the program's UUID through a cache
of its own may answer from what it read of that UUID before, whatever the files say now: `atos` does (a probe of this
package: a program whose object was rebuilt with other lines, or removed, still got the first line), so a test that
compares a stack trace with `atos` reads the copy's dSYM only where `atos` had not read that program before. The
packed dSYM changes what a handed-over `tests_stacktrace` exercises (DESIGN 1316 kept the copy as built for this):
its tests of the debug map's reader (`ChainDwarf4`, `ChainDwarf5`, `OtherThread`, `ToString`, `SharedLibrary`,
`AgainstAtos`) read the dSYM beside the copy, which every reader takes before the map, and never the map's objects.
The reader of the debug map is exercised only by a run in place, the seat's own `--test tests_stacktrace:FILTER`,
which runs the program in its build directory under the build path.

A program run away from its build reads its tree and its helpers from the environment first: `SGCL_TEST_SOURCE_DIR`
(`tests/source_root.h`) and `SGCL_TEST_HELPER_DIR` (`tests/helper_path.h`), with the paths its build compiled in only
where they are unset. The answer, and `handover.json` in the directory, give per program the composition it was built
from, the directory, the tree, the helpers and the command that runs it:
`cd <tree> && SGCL_TEST_SOURCE_DIR=<tree> SGCL_TEST_HELPER_DIR=<helpers> <program>`, to which the agent adds its
filter. A program run so reads nothing of the build path and starts nothing of it, whatever the seat builds next.

A test program of the seat's build that runs without both variables anywhere but inside the build directory it was
built in, as that directory stands now, stops at its start with status 2 and a line that says why and how to run it
(`tests/seat_guard.h`, included by `tests/source_root.h` and `tests/helper_path.h`): run so, it would read another
package's sources, helpers and objects through the build path. The guard is compiled in only where the build files
were configured with `SGCL_TEST_SEAT_GUARD=ON`, which only the seat does; it then defines `SGCL_TEST_BUILD_ROOT`, the
build directory, beside `SGCL_TEST_SOURCE_ROOT`, one definition for every test program, so that the precompiled
headers stay shared. A program of a plain build of the tree runs as it always did. Inside its build directory, as the
seat runs it, the program reads the build path, which then holds its own directory.

A hand-over directory is removed by the seat, before it serves the next request, once it is older than
`--keep-hours` (24 by default), or by a `--drop` of its package; never because a package was merged, a request of the
tip's own branch included. A request stopped before it was answered, refused, or ended by an error of the seat leaves
none.

A configure the seat runs first removes `<build>/tests/helpers/`, and the seat runs one itself whenever a build file
of the composition changed (a `CMakeLists.txt` or a `*.cmake` file), the configure ninja would otherwise run inside
the build: CMake's `file(GENERATE)` never removes a list it no longer writes, so without it a list a former
composition's build files wrote would stand in for one the current build files do not write, and a program naming a
helper no list names would be handed over. A listed helper ninja does not find up to date in the composition refuses
the hand-over too: it is a file a former composition built, which the program's build did not bring up to date (no
dependency of it). Ninja decides it by a dry run (`ninja -n`) through a manifest of the seat's own, in a temporary
directory, that includes the build directory's `build.ninja` and that no edge produces: on a tree whose build files
glob their sources with `CONFIGURE_DEPENDS`, as sgcl's do, a plain dry run plans only the regeneration of the build
files ("Re-checking globbed directories...", "Re-running CMake...") and never reaches the helper, and the regeneration
has already run in the request's build. The helper is stale when a build of it would run its own edge: more edges
than a build of all its inputs alone (`ninja -t inputs -E -0`, every input down to the sources, order-only ones
included, as the paths stand: without `-E` ninja quotes a path holding `@` or a space, which then names no target),
so that an order-only input still to be built is not taken for the helper's work. The inputs reach the dry run as one
phony edge of the seat's manifest, never as arguments (a helper linking `libsgcl.a` has some 1600 of them, 118 KB,
and the list grows with the library); a phony edge runs nothing and is not counted. Neither step writes anything in
the build directory (`ninja -t query` would compact its `.ninja_log` when the compaction is due). A helper that is no
output of the build files (a directory a step writes) is not checked.

The seat's own A/B runs start each side as its handed-over command does: in that side's tree copy, under `env -i` with
only `SGCL_TEST_SOURCE_DIR` and `SGCL_TEST_HELPER_DIR` set to that side's tree and helpers.

### The old code

`--old-code P` builds two programs. `new_P` is `P` of the package's composition. `old_P` is `P` of the old code: the
directory's tip, with the package's test files laid over it (the set's files under `tests/`, or those `--old-file`
names, each one of the set), so that the new tests meet the code without the change. In a fix round the old code is
the previous round's: `--old-revision R` names that commit, and the old side is the tip with the files of `R` (its
difference against its own merge base with the tip) and the test files of now laid over them. The old side is laid
and built in the package's old directory, the new in its own, and each is handed over with its own helpers and tree.
The old directory is kept between requests and rounds and laid with nothing but old-code compositions: a second check
compiles the test files that changed since the first, and a fix round's check what its previous round's files change.
With `--old-code-run` the seat runs `old_P` itself and gives the verdict: failed on the old code, as expected, or the
new tests pass on the old code. It runs it without `--gtest_brief`, so that the log keeps each test's `[ RUN      ]`
line: a program a signal ends (the step's `exit` is −N, `timed_out` false) prints no `[  FAILED  ]` line for the test it
ended in, and `tools/progress_check.py` reads that test from the last `[ RUN      ]` line with no end after it (package
1540). A seat's run of a test program (`--test`) keeps `--gtest_brief=1`.

### The gate's checks

`--check NAME` runs one of the merge gate's checks that read a build directory, in the package's, on the request's
composition, with the script and baseline of that composition, from the directory's tree as the request laid it,
never the runner's own:

| Check | What the seat builds first | The command, in the package's directory |
|---|---|---|
| `rules_lint` | nothing: the configure, then the tool's own configure of a compile database under the memo (`<builds>/memo/rules_lint/cdb`), which it reads | `python3 tools/rules_lint.py -j J --memo <builds>/memo/rules_lint --memo-verify 16 --json <rows>` |
| `coro_stack_spill` | the library | `python3 -I tools/coro_stack_spill.py -j J <the library's objects>` |
| `include_cleaner` | nothing: the configure, whose flags it reads | `python3 -I tools/include_cleaner.py --check --changed <tip> --build <build> -j J` |

The base is the directory's tip, so a check reads what the package brings to that tip, as the gate reads the branch
against its merge base. `rules_lint` and `include_cleaner` read no build, so they run after the configure and before
the request's build: a rules-lint finding of the tip's plugin in a library unit stops that build (every build of the
seat loads the plugin), and their answers stand all the same. Such a build's answer names the finding's lines as a
rules-lint finding of the tip's plugin, and `not_run` lists the runs it left undone (`coro_stack_spill`, a test, a
ctest entry).

`rules_lint` runs as the merge gate runs it, over the whole tree (DESIGN 1525): every unit of the build files, with a
memo of its own under `--builds`, outside every directory, one for the whole seat, as `gcc_check`'s is. The memo answers
a unit whose inputs a former run read (its compile line and every file it read, by content), so a request pays for the
units its change reaches, and `--memo-verify 16` reads 16 answered units again and compares, as the gate does. The
memo's key holds every file a unit may read, so a change of a widely included header, and the first check after a tip
move that reaches many units, costs close to the cold run (about 670 s on the trial), paid once for the same contents. A
run over part of the tree (`--changed`, the form the seat used before) checks no mark and leaves out the findings that
depend on other units, which the tool decides only over the whole tree: it passed a mark with no finding on its line,
which the gate's run then refused. The answer names what the gate would refuse for this package, read from the rows the
run writes (`--json`) and its `== marks` section: a finding that is new against the baseline, and a mark with no finding
on its line or without a reason; never an information row, a baselined or a marked one. Each is `refused` with its file,
line and code and whether the package changes the file, the package's files first; `refused_in_change` and
`refused_elsewhere` count them. A refusal in a file the package does not change is the tip's or an effect of the change
elsewhere (a mark the change left without its finding); its failing line says "a file the package does not change",
without telling the two apart, and the gate refuses both alike. The answer gives also the peak memory of the tool's
driver process (`maxrss`, in bytes on macOS and in KB on Linux, as `getrusage` gives it).

`coro_stack_spill` gets the objects of the library target in this composition from ninja's graph (`ninja -t inputs
sgcl`), never the directory as it stands: a source a former composition of the package added leaves its object in
the build directory after the package took it out again. The answer gives per check its exit status, the counts of
its summary line (`new`, `baselined`, `marked`, `fallback` and the codes of `rules_lint`; the clones with a finding;
the removals, additions, new and baselined of `include_cleaner`), `read`, what it read (units, objects, files) and
`nothing_to_read`, set when the tool read nothing (`include_cleaner`'s "nothing to read"), which tells a change with
nothing to check apart from one checked with 0 findings; the selection lines of `include_cleaner` (which changed files
chose which files), `summary`, the summary line itself, the blob of the script it ran, and `output`,
the path of its full output in the request's hand-over directory. The tools print their findings on standard output
and their summary on standard error, both into that file; the seat runs them unbuffered (`python3 -u`), and reads a
summary wherever it stands in a line. The client prints the summary line and the first 20 failing lines of a check
(the answer keeps 60, the output all). A check that fails makes the request's outcome failed, as a failing test does.
`include_cleaner`'s status 77 (no `clang-include-cleaner` on the machine) is ok with a note, as the gate takes it.

### The author's checks

Four tools of the tree start a compiler over its headers and read no build: the layout asserts, the second compiler's
syntax check, the headers' budget and the inline audit (RULES section 11, points 7 and 9). An author runs them before
READY through the seat, by the same `--check NAME` (DESIGN 1468); none is the merge gate's, and `--verify --checks`
still asks for the three above alone. Each runs in the package's directory on the request's composition, with the
script, table and baseline of that composition, after the configure and before the request's build, under the build
wrapper (it takes a build slot as a build does), its full output in the hand-over directory:

| Check | Its compiler | The command, in the package's directory | What it reads |
|---|---|---|---|
| `layout_asserts` | the one the ctest `layout_asserts_check` names, with its flags: the build's compiler and `SGCL_TOOL_CXX_FLAGS` (the preset's clang, the system's libc++) | `python3 -I tools/layout_asserts.py <tree> --check --cxx C --cxx-flags=F` | every module's table, whatever the change |
| `gcc_check` | the tool's own: Homebrew's `g++-16` (`$SGCL_GCC` in the runner's environment names another) | `python3 -I tools/gcc_check.py --root <tree> -j J --memo <builds>/memo/gcc_check` | every public header under `sgcl/`, a header whose unit's inputs a former run read answered by the memo |
| `header_budget` | the one the ctest `header_budget` names: Apple's clang on Apple, whose numbers the table holds | `python3 -I tools/header_budget.py --root <tree> --cxx C -j N --report <headers>`, N the entry's `-j` (3), at which the table's milliseconds were measured | the headers the change reaches (below) |
| `inline_audit` | the tool's own: the `clang++` of the runner's `PATH` (Apple's) | `python3 -I tools/inline_audit.py <tree> <header> <list>`, once per header | each header under `sgcl/` the change changes |

None needs anything built: the configure alone gives the two ctest entries their compiler, and a request that names
only checks of this kind builds nothing (the build step says `configure_only`). A configuration that registers no such
entry (a compiler other than clang for `layout_asserts_check`) answers the check with no verdict.

`layout_asserts` out of date names each header and the lines that differ, as the tool prints them. The seat then makes
what the author needs: the same script, without `--check`, rewrites the asserts in a clone of the tree's `sgcl/`, the
script and `tools/move_bodies.d/` in a directory beside the package's (all the tool's probe reads), and the difference
of each stale header is handed over as `check-layout_asserts.patch`, with paths from the root; the clone is removed.
The author lays it in its own worktree, `git apply <the patch>`, and asks again; the seat writes into no worktree, and
the package's directory keeps the composition as the request laid it. The answer gives `stale`, `patch` and
`lay_with`; a regeneration that fails says so in `patch_error`.

`gcc_check` reads what the merge gate reads: every public header, against the composition's baseline, with the memo
of DESIGN 1341, one for the whole seat. A header's memo key is everything its compile reads (GCC's binary and version,
the compile line, the tree's root, every file its `#include` lines can reach with the hash of its content), and the
build path is one, so an output a run of one package stored answers another package's header only where the inputs are
the same files; the tool's own guarantee is that its findings, their count per line and the baseline's verdict are
those of a run without the memo. The gate runs the same command over the same tree (the branch merged onto the tip),
so for the same change both read the same headers and compare the same findings with the same baseline; a subset of
headers would not do, since the baseline counts a key over the whole tree. What differs is what any check here
differs by: the seat's tip is its directory's, which may be behind the tip the gate merges onto. The memo lies under
`--builds`, outside every directory: no drop removes it, and the tool prunes an entry no run used for 14 days.

`header_budget` reads the headers a change reaches, never the whole table for a change of one header: the headers under
`sgcl/` the change changes or removes, every header of `sgcl/` whose `#include` lines reach one of them (an angled name
from the root, a quoted one beside the including header first, each branch of an `#if` counted, as the tool reads its
own include graph), and the header of every row of the table the change changes; the tool then checks those of them its
table checks. A change of the tool or of a line of the table that is no row (`check`, `via`, `inline`, `hot`, `flags`)
reads every header the table checks; a change with none of these reads nothing, and the answer says so
(`nothing_to_read`) without running the tool. The answer's `rows` give per header its preprocessed lines and parse
milliseconds, the row's budget and whether it failed; the parse time is the least compiler CPU time of the tool's three
parses, the form DESIGN 1300 reads a build time in under load (the seat serves one request at a time, beside the gate's
and the agents' work). A row a package raises is a row of its own table, `tools/header_budget.txt` or its module's
file under `tools/header_budget.d/`, in its own worktree.

`inline_audit` reads each header under `sgcl/` the change changes as its own umbrella, so that every body of it is in
the list; a header under a `detail/` directory that clang does not read alone is read through its module's umbrella,
`sgcl/<module>.h`, where that umbrella's `#include` lines reach it (read as text), and is not read otherwise: no list
would hold its bodies. The lists are handed over (`inline_audit/<header>.tsv`); the answer names the bodies of the
changed headers that RULES section 5 asks a written reason for, over 3 lines and neither a template nor constexpr, and
the coroutine bodies that are no template. The tool lists and does not judge (the reason stands in the header budget's
table, whose inline rule fails on a body without one), so such a body does not fail the check; a header clang does not
read does. The tool's status 1 is clang's error only with its own line saying so; status 1 without it (no `clang++` to
start, a traceback) is no verdict.

A tool's verdict is its own: 0 findings, or its findings, by its exit status and its summary line. A run that gives
none is not passed, never taken for 0 findings: the composition without the tool, a status the tool does not give for a
verdict (`gcc_check`'s 77 without GCC, a crash), its summary line missing (`layout_asserts` stopping with a message,
status 1, where the dump names no layout for a type), a summary that contradicts the status, or the cap. The answer
then says why in `no_verdict`, and the client prints it as `no verdict: …`. A check with nothing to read runs no tool;
the client says `nothing to read, no run` where another step gives its exit status. Of `header_budget`'s rows the
client prints the failing ones first, every one of them, and marks a row over its milliseconds with its lines inside
(`FAIL on time alone`).

What they cost, measured on the real tree by a runner of their own (agent-release, J 12, 2026-11-18, load 14 to 26;
wall seconds of the check, the tools' CPU in parentheses):

| Change | `layout_asserts` | `gcc_check` | `header_budget` | `inline_audit` |
|---|---|---|---|---|
| none (the package's tools alone) | 14.9 s (15 s) | 115 s (1164 s), memo cold: 1345 misses | nothing to read | nothing to read |
| none, again | 18.5 s (17 s) | 2.9 s (2.5 s), 1345 hits | nothing to read | nothing to read |
| `sgcl/compress/snappy.h`, a leaf | 16.0 s (16 s) | 14.8 s (21 s), 4 misses | 17.0 s (27 s), 3 headers | 4.3 s (4.7 s) |
| `sgcl/core/aliases.h`, widely included | 24.6 s (21 s) | 162 s (1177 s), 643 misses | 318 s (3374 s), 780 headers, at `-j 12`; at `-j 3` at most the whole table's 684 s (below) | 0.9 s (1.0 s) |

`layout_asserts` reads every table whatever the change, about 15 to 25 s. `gcc_check` costs what the change's headers
cost to compile again: seconds for a leaf, a cold run's share for a header most include. `header_budget` costs a
second or two per header the change reaches; the run of the last line was made at `-j 12` and read four rows over
their milliseconds (one to seven percent) where the tool's figures assume three parses at once, so the check now runs
at the entry's `-j 3`. The whole table at `-j 3`, 980 headers, took 684 s (the ctest `header_budget` through the seat,
2026-11-18), which bounds what any change reads, about 11 to 12 minutes; the check parses every header it names
three times, also those whose row has no milliseconds, which the ctest times only where a row has them, so its cost per
header lies somewhat above the ctest's. `inline_audit` reads only the changed headers, a few seconds each.

A change can also leave a header unreached: a public header drops its last include of a header under `detail/`. The
tool fails such a header ("no public header includes it") only when it reads it, so the check reads the include graph
of `sgcl/` as text twice, at the tip (the changed headers as the tip holds them) and in the composition, and names
every header that some public header reached at the tip and none reaches now (DESIGN 1468, the round of its review).

`header_budget`'s parallelism is the `-j` of the composition's ctest `header_budget` (3 in this tree), the one at
which the table's milliseconds were measured; only a configuration without that entry's `-j` runs at the request's J.
A run beside a loaded machine still slows each parse's CPU time, so a row whose milliseconds lie within a few percent
of its budget can read red where its lines are well inside theirs. The tool's verdict stands, and the check is not
passed; the answer's `rows` give each row's lines and milliseconds beside its budgets, from which the author tells a
row the change grew from one the load slowed, and asks again for the latter.

### Compile time

`--compile-time FILE` names a header or a unit. The seat lays the directory's tip alone in the package's aside
directory, compiles each named file twice, one after the other, then lays the package's composition there and
compiles them twice again, in one series before the request's build: a header as a unit of its one `#include`, with
the build directory's compiler and flags as a program compiles it (`CMAKE_CXX_FLAGS` and those of its build type, the
SDK, `-std=c++20`, the tree's root on the include path); a unit by its compile command in the build directory (`ninja
-t compdb`), without its launcher, its dependency file, the precompiled header and the rules lint plugin, which are the
build's and the lint's costs, not the file's. Each compile is measured by the compiler's CPU time (`wait4`) and by
`-ftime-trace`'s "Total Frontend" and "Total Backend"; the figure of a side is its compile with the least CPU. A file
one side lacks is `absent`. The answer gives per file the four compiles and the line
`COMPILE: <file> before <figure> after <figure> (…)`, in the form `tools/progress_check.py` reads.

### A ctest entry

`--ctest NAME` names an entry the composition's build files register (`ctest --show-only=json-v1`); any other name
refuses the request. The seat reads the entry's command from the build directory's `CTestTestfile.cmake` and builds,
in the request's one build, what it names there that ninja builds: a program, the objects of a target; every output a
list file of the build directory the command names holds, one a line (a file CMake wrote; `shared_exports` names
`tests/shared_exports_programs.txt`, the objects of the test programs it reads: DESIGN 1615), a line that is no
output of the build changing nothing (for `shared_exports` that list holds 1264 objects of 69 test programs; in a
package's directory at the tip of 2026-12-01, 935 of them out of date, building them with 68 of the programs (`log_level_program` must not link; the seat itself builds the objects alone) took 956
compiled units, 3913 s of the compilers' CPU time, 208.6 s at J 24; a later request builds what changed since); where
it names the build directory itself (an install of the build, a build of a target in it), also the files the build's install
step copies from it. Then it runs `ctest -R '^NAME$' --output-on-failure` in the build directory under the request's
cap; a build the entry starts itself (`cmake --build … --target X`) runs at the request's J
(`CMAKE_BUILD_PARALLEL_LEVEL`) through the meter. The answer gives the status, whether it passed, what was built first
and the last 40 lines of the output. What the entry writes into the directory and git does not ignore is put back
before the package's next request; what the tree ignores (a tool's `__pycache__/`) stays.

### The fuzz harnesses

`--fuzz HARNESS` builds the harness by `tests/fuzz/run.sh`'s own build step in the package's directory, and that script
builds incrementally for every use of it, with ninja, which it needs on the `PATH` (without it, it stops before any
build with a line saying so): it writes a build file per harness (`build-fuzz/ninja/<name>.ninja`, its records beside
it) and compiles the harness's object, `build-fuzz/bin/<name>.o`, again only when the harness, a header it includes (the
compiler's dependency file says which) or its command changed, and links the program again only when an object, the
tables or the library changed. `memory.cpp`'s object is one per set (the library's settings of a harness's
`// fuzz library:` line and its `// fuzz std:` standard), `build-fuzz/bin/memory.<library>.<standard>.o`, built under
the library's lock. Every name `run.sh` gives (the program `build-fuzz/bin/<name>`, its object and build file, the
corpus `build-fuzz/corpus/<name>`, the crashes `build-fuzz/crash/<name>`) is the harness's file name without
`_fuzz.cpp`, so a harness's name is its own across the tree. Before it makes a directory, takes the lock or starts a
compiler, `run.sh` refuses with status 2: a harness that is not there at the path given from the tree's root (an
absolute path included); a name of other characters than lower-case letters, digits and `_` (the volume may fold case,
and a dot would meet a set's program, `<name>.overflow`); and, with a line naming both paths, a harness whose name
another source would be built under, a `<name>_fuzz.cpp` anywhere under `tests/` but its `seeds/` directories (inputs,
never sources), compared without case, or the runner's own `tests/fuzz/<name>.cpp`. A `--fuzz` request of such a harness
fails so (DESIGN 1616). Compile and link stay two steps (in one, clang runs `dsymutil` over the program). The fuzz
library itself, `build-fuzz/lib` and `lib-<settings>`, is configured with Ninja (DESIGN 1344), so that a source added to
or removed from the library compiles what it reaches, not the whole library again; a library directory an earlier run
configured with another generator, which CMake would refuse, is configured again from scratch (`--fresh`) with one line
naming it and its generator, and its library is then built whole once. The binary and the variables are those of before
(`SGCL_FUZZ_BINARY`, `SGCL_FUZZ_BUILD_ONLY`, `SGCL_FUZZ_LIBS`, the agents' `--fuzz`, the stage close's runs,
`memory_replay.sh`). `run.sh` reads the libraries a harness's oracle needs from its includes itself
(`tests/fuzz/libs.sh`: `<openssl/...>`, `<zstd.h>` and the others), `SGCL_FUZZ_LIBS` added to them when set, so no
caller sets them.

### Figures

Measured on the real tree in a seat of its own with the tools of this form (`agent-release`, `-j 12`, the build slot,
2026-11-12, load 56 to 84 from the other agents' work), on the packages in flight as their worktrees stood. The tip
was 2c11f27f1, then 0100488ec, the merge of a package of 43 files; a unit is one compile, the seconds are the request's
from its start to its answer.

| Request | Directory | Units | Seconds |
|---|---|---|---|
| proof-money, `--target tests_math`, the seat's first request: the base made and built from nothing | made from the base, 6.2 s | the base 846 units in 252 s (1566 s user and 105 s sys of the compilers); the directory 98 | 359 |
| gate-own-copy, `--target sgcl`, after it | made from the base, 8.8 s | the base 0; the directory 0 (the package changes tools alone) | 18 |
| proof-money again, after gate-own-copy's request | its own, kept | 0 | 1.2 |
| proof-money, the same again | its own, kept | 0 | 1.1 |
| the base's follow when the queue was empty, after the tip moved to 0100488ec | the base | 98 (re-configured, 504 s user of the compilers) | 114 |
| rewrite-zstd-opt, `--target tests_compress`, its first request at 0100488ec | made from the base, 7.1 s | the base 46 (`tests_compress`, new to it); the directory 84 | 155 |
| proof-money, which merged 0100488ec meanwhile: `--remake` | removed and made again from the base, 9.0 s | 1 | 28 |
| proof-money, `--hand tests_stacktrace` | its own, kept | 8 | 23 |

A directory's copy is a clone: it costs the blocks its builds write, 24 MB for gate-own-copy's, 46 MB for
proof-money's after its remake, 298 MB for rewrite-zstd-opt's (its library's archive, 154 MB, written again whole),
while `du` counts each whole, 723 to 833 MB, as it counts the base, 832 MB (its tree 290 MB). The handed-over
`tests_stacktrace` of the last row ran from its hand-over directory with its packed dSYM after the build path was given
back: its 37 tests passed; with the dSYM moved away, 7 of its 12 `Stacktrace` tests failed, `AgainstAtos` among them,
their objects no longer under the build path.

The other compositions in directories of their own (DESIGN 1373), measured on the real tree in a seat of its own
(`agent-release`, `-j 12`, the build slot, 2026-11-13, load 16 to 25), for the package rewrite-zstd-opt as it was
merged (two headers, two sources and three test files over its base 20de4ab4d, the trial's tip), the base made at its
first request:

| Request | Directory | Units | Seconds |
|---|---|---|---|
| `--measure bench_compress`, the first: the base built from nothing, then side A and the package | the base 810 units in 137 s; the tip directory made from the base; the package's | side A 0, the package 39 | 0.2 and 13.8 |
| `--old-code tests_compress` | the old directory made from the base, which had not built `tests_compress` | the old code 50, the package 50 (`tests_compress` new to both) | 23.5 and 27.4 |
| `--measure bench_compress` again | the tip directory, side A kept | side A 0 (handed over from `kept/`), the package 0 | 18.5 and 0.4 |
| `--old-code tests_compress` again | the old directory | the old code 0, the package 0 | 0.4 and 0.4 |
| another package of the same files, `--measure` and `--old-code` with the tip and old directories made from its own directory (the test hook of case 98c) | made from the package's directory | side A 39, the old code 84 | 16.3 and 34.3 |

A kept side A compiles nothing; its 18.5 s are the hand-over's clones of the tree it was built from, some 290 MB of
files, which a side A that builds clones too, outside its build step. The blocks written since each directory was
made: the package's 311 MB, the tip directory's 2 MB (made from the base) and 209 MB (from the package's), the old
directory's 119 MB and 329 MB; `du` counts every directory whole, 780 MB to 1.08 GB, the base 781 MB, as it counts a
clone.

The checks, measured on the real tree in a seat of their own with the tools of DESIGN 1311 (agent-release, `-j 12`, load
18 to 28, 2026-11-12), for a package that changes test sources and the rules lint (tool-peer-stores 3ae71dc35 on the tip
bc4c199d8): the library built from nothing, 790 units, 1243 s user and 68 s sys of the compilers' CPU, 130 s of wall
time; then `rules_lint` with the package's own tool, in the form `--changed` of then, 9 units read, 0 new, 11 s (18 s of
CPU), the package changing no header; `coro_stack_spill`, 789 objects, no finding, 16 s (107 s of CPU over its 12
processes); `include_cleaner`, nothing to read (the package changes nothing under `sgcl/` or `src/`), 0.2 s. A second
request of the same package: the compile time of a header, a unit of the library and the package's new test unit, 12
compiles and two re-configures in 27 s; `install_check`, the archive of the optional headers built first (17 units, 11 s
of CPU), then the entry, passed in 5 s.

The form of DESIGN 1525, measured on the real tree in a seat of its own (agent-release, `-j 12`, the build slot,
2026-11-21, load 24 to 40), a clone whose tip was 9ea6c254e: a package's first request built the base, the library
alone, 796 units in 133 s. A request for `all` of another package was split into ten configurations, nine variants
of the library (`sgcl_codec_portable`, `sgcl_crypto_portable`, `sgcl_diagnostics`, `sgcl_hash_portable`, `sgcl_log1`,
`sgcl_log3`, `sgcl_optimized_log2`, `sgcl_shared_engine_images`, `sgcl_time_tzdata`), each 815 to 909 units in 115 to
150 s, then the main configuration with every program, 1526 units in 499 s; nothing of `all` was left after them, and
the request was answered 1610 s after it arrived. A request of the first package that arrived while the first piece
built waited 107 s, the rest of that piece, and was served before the second. The same package's next `all`, with a
source made not to compile in `sgcl_hash_portable`, built three variants (one unit each), failed at the fourth and was
answered at once, the other six configurations cancelled. `--check rules_lint` in the gate's form read 2128 units: 670
s (4804 s of CPU) with an empty memo, 40 s with the memo of that run, the tool's peak 2.6 GB; the form before it,
`--changed` over the dependency scan, read 19 units of the same package in 21 s after an 18 s scan, its peak 1.2 GB.

## Running it

The runner is started by the coordinator's session, as a command in the background that starts it again whenever it
ends, whatever its status but 4:

```sh
while :; do
    python3 -I tools/build_seat.py --queue QUEUE --repo CHECKOUT --builds BUILDS \
        --wrapper "sh .agent/handoff/with_slot.sh" --max-jobs 12
    [ $? = 4 ] && break
    sleep 2
done
```

The runner makes the queue's directories at its start, a new queue included (a runner of `--once` on a new queue makes
them and leaves, finding it empty); the client refuses a queue no runner has made yet ("not a seat queue (no
incoming/)"), so a new seat is started before anyone asks it.

`CHECKOUT` is a checkout of the repository (the main one): the runner reads its git objects and fills the directories'
submodules from its submodule directories; it never writes the checkout's files or the repository and never builds in
it. Its `external/googletest` must be filled; the runner refuses to start on a checkout with an empty submodule
(status 2), naming it and the step that fills it, as RULES section 10 says for a worktree:
`rsync -a --exclude .git <main checkout>/external/googletest/ CHECKOUT/external/googletest/`. The options:

| Option | Meaning |
|---|---|
| `--queue DIR` | the queue directory |
| `--repo DIR` | the checkout of the repository |
| `--builds DIR` | the build path, the base, the directories, the store |
| `--tip-ref REF` | the branch whose tip the base follows (`conservative-stack`) |
| `--wrapper CMD` | the command every build runs under (the build slot) |
| `--max-jobs N` | a cap on the J of every request (0: none) |
| `--poll S` | how often an idle runner looks at the queue (1 s) |
| `--keep-hours H` | the age past which an answered request's hand-over directory is removed (24) |
| `--min-free-gb G` | no directory is made while the volume of `--builds` has less free (20) |
| `--no-idle-follow` | the base follows the tip only before a directory is made from it, never when the queue is empty |
| `--once` | serve until the queue is empty, then exit |

`--tree`, the seat's one checkout of an earlier form, and `--piece-units` and `--piece-harnesses`, the integration's,
are refused with status 2 and a word of why.

The runner's exit status: 0 after `--once` found the queue empty, or after a stop; 1 when the interpreter itself
failed; 2 for a bad setup (no checkout, an empty submodule, an option of a former form); 3 when another runner holds
the queue (it names the first's process); 4 when the build path is held and its owner file and directory disagree (the
coordinator renames it back or removes it, then starts the runner again).

No request ends the runner. A request that does not read, or whose fields are of a wrong type or form (a path outside
the tree or naming `.git`, a blob that is no object id, a file named twice, a mode no file has, a base that is no
commit, a target or program that is not a name, a page that is no `.md` file under `docs/` nor `README.md`, a preset its
tree's presets file does not define or does not read, a remake that is no `true` or comes with a probe), is refused
with nothing done, and so is a request of a former form (a commit, version 2, an integration), a withdrawal and a
`scratch` field; an error of the seat's own while it serves a request is that request's answer, failed with the
error's type and message, the run's process group ended and the directory renamed back. The queue lives on disk, so a
restart loses no request. A runner that gets SIGTERM or SIGINT ends the build or run in flight (its process group, as
at a time cap), gives the build path back to its directory, puts the request it was serving back into `incoming/`
under its own name, so that it is first again, removes that request's hand-over directory, and exits with status 0;
the loop above starts it again, with the tools of the checkout as they are then. A request still waiting stays in
`incoming/` untouched. To stop the seat, end the loop first, then the runner. A runner whose interpreter dies
(SIGKILL, a crash) leaves its request in `active/` and maybe the build path held: the next runner, which the loop
starts, gives the build path back as "The build path" says, answers the request as failed with that reason and does
not run it again, since what it did half-way is unknown, and removes its payload. Every git the runner and the client
start runs in the C locale (`LC_ALL=C`), so that what git writes in words reads the same on every machine.

A seat of an earlier form is switched to this one by stopping its loop and then its runner (SIGTERM puts the request
in flight back; SIGKILL would leave it answered as failed) and starting the loop above with the tools of this form,
the same `--queue` and `--builds`: the first start removes `packages/`, `presets/`, `integration/` and `scratch/` under
`--builds`, each named with its size in the log, with their worktree entries by name. A request a runner of the
earlier form had in flight and that a SIGKILL left in `active/` is answered as failed; one put back by SIGTERM is
served in this form, its package's directory made from the base at its first request.

The tools of DESIGN 1525 take the same queue and builds as they stand. The base's `state.json` may list `all` among a
configuration's targets, from a request of before: it is read only to spare a second follow at the same tip, so the
next follow to a new tip drops it, and nothing is reset. The runner makes `split/` in the queue at its start. A request
for `all` waiting in `incoming/` is split when it is served; one in flight at the switch is put back by the stop and
split then. The rules lint's memo, `<builds>/memo/rules_lint`, is made by the first `--check rules_lint`, which reads
every unit (cold); the figures are under "Figures".

An agent asks from its own worktree; the package is the worktree's branch, and the set is what its worktree holds
against the base, committed or not:

```sh
python3 -I tools/build_request.py --queue QUEUE --preset agent-release -j 12 --hand tests_io
python3 -I tools/build_request.py --queue QUEUE --preset agent-release --old-code tests_io
python3 -I tools/build_request.py --queue QUEUE --preset agent-release --old-code tests_io --old-revision 1a2b3c4d5
python3 -I tools/build_request.py --queue QUEUE --preset agent-release -j 12 --check rules_lint \
    --check coro_stack_spill --check include_cleaner
python3 -I tools/build_request.py --queue QUEUE --preset agent-release -j 12 --check layout_asserts \
    --check gcc_check --check header_budget --check inline_audit
python3 -I tools/build_request.py --queue QUEUE --preset apple-release -j 12 --measure bench_io \
    --measure-file benchmarks/io/io.cpp
python3 -I tools/build_request.py --queue QUEUE --preset agent-release --compile-time sgcl/io/reader.h
python3 -I tools/build_request.py --queue QUEUE --preset agent-release --ctest install_check
python3 -I tools/build_request.py --queue QUEUE --withdraw ID
python3 -I tools/build_request.py --queue QUEUE --status
python3 -I tools/build_request.py --queue QUEUE --list
```

A reviewer's probe of the branch `fix-x` with its own changed file, `REVIEW/reader.h`. The client is the main
checkout's, run from the main checkout (or named by its path there, `MAIN/tools/build_request.py`); the reviewer's file
is given by its absolute path, since a relative one is read from the working directory. The probe builds the branch
as committed, never what the author's worktree holds uncommitted:

```sh
cd MAIN
python3 -I tools/build_request.py --queue QUEUE --repo MAIN --revision fix-x \
    --file sgcl/io/reader.h=REVIEW/reader.h --preset agent-release -j 12 --hand tests_io
```

The coordinator, after a package merged `conservative-stack` (its next request is refused until then), and the merge
gate at its step 5b, whose answer must be at the tip; then the gate's verification, and the drop at a merge or when a
package is dropped (status 0 the drop done, 1 failed, 3 the wait ended with the drop still queued):

```sh
cd WORKTREE
SGCL_BUILD_SEAT_COORDINATOR=1 python3 -I MAIN/tools/build_request.py --queue QUEUE --remake \
    --preset agent-release -j 12 --check rules_lint --check coro_stack_spill --check include_cleaner
cd MAIN
python3 -I tools/build_request.py --queue QUEUE --verify ANSWER fix-x --at-tip --checks
python3 -I tools/build_request.py --queue QUEUE --branch fix-x --drop --wait 900
```

The client's options:

| Option | Meaning |
|---|---|
| `--queue DIR` | the seat's queue (else `$SGCL_BUILD_SEAT_QUEUE`) |
| `--branch B` | the package (the worktree's branch) |
| `--repo DIR` | the checkout the set and the repository are read from (the working directory's, else the tool's) |
| `--tip-ref REF` | the tip the base is taken against (`conservative-stack`) |
| `--revision R` | the set of a committed revision, not of the worktree (a reviewer's probe) |
| `--file PATH=FILE` | a file from anywhere laid at `PATH` over the set (a reviewer's probe) |
| `--preset P`, `-j N` | the build directory's preset and the J |
| `--target T` | a target to build |
| `--hand P` | a program to build and hand over |
| `--old-code P`, `--old-file PATH`, `--old-revision R`, `--old-code-run` | the old-code pair, its test files, the previous round's commit, the seat's verdict |
| `--measure P`, `--case NAME=ARGS`, `--field NAME`, `--runs N` | the A/B sides; with cases, the seat's own runs |
| `--measure-file PATH` | a benchmark source of the set, under `benchmarks/`, laid over side A too (with `--measure`); a path elsewhere, one the set does not hold, or one without `--measure` is refused with the reason |
| `--fuzz HARNESS` | a fuzz harness to build and hand over |
| `--probe FILE.cpp` | a source to compile and hand over |
| `--test P[:FILTER]`, `--pages PAGE` | the seat's own runs |
| `--check NAME` | a check in the package's directory, on the request's composition: one of the merge gate's, `rules_lint`, `coro_stack_spill`, `include_cleaner`, or an author's that starts a compiler over the headers, `layout_asserts`, `gcc_check`, `header_budget`, `inline_audit` |
| `--compile-time FILE` | the `COMPILE:` figures of a header or a unit |
| `--ctest NAME` | a ctest entry built and run |
| `--cap S` | the time cap of every run; of a hold, its length |
| `--json FILE` | a request file whose runs (and fields) are added; one holding `commit`, `alone` or the action `withdraw` is refused, and one holding `remake`, `priority` or the action `hold` without `SGCL_BUILD_SEAT_COORDINATOR=1` |
| `--remake` | the coordinator's, with a build of the package's own files: its directories of that configuration made again from the base at the tip; refused without `SGCL_BUILD_SEAT_COORDINATOR=1`, and with `--drop`, `--hold`, `--revision` or `--file` |
| `--priority` | the coordinator's, with a build or a drop (the merge gate's): served before every request that waits without it, those of `--priority` in the order they arrived; refused without `SGCL_BUILD_SEAT_COORDINATOR=1` |
| `--drop` | remove what the package owns: its directories, its hand-over directories and the payloads of its answered requests |
| `--list` | what the seat holds: the base and every directory with sizes, its tip and what it holds; per package its hand-overs |
| `--verify ANSWER COMMIT`, `--at-tip`, `--checks` | whether an answer built exactly `COMMIT` on its tip; that tip the tip now; the three checks ok |
| `--hold`, `--release ID` | the coordinator's: hold the queue, release a hold; refused without `SGCL_BUILD_SEAT_COORDINATOR=1` |
| `--wait S`, `--no-wait`, `--wait-id ID`, `--status` | how and for what to wait; the build path, the base, the directories and who waits |
| `--withdraw ID` | remove a request of this package (the worktree's branch, or `--branch`) still waiting in `incoming/` |

`--commit`, `--alone`, `--scratch`, `--integration` and `--phase`, options of former forms, are refused with status 2
and a word of why: the seat builds files (`--revision` takes a committed revision's), every request is its directory's
tip and one package's files, a reviewer's probe builds in a directory of its own (DESIGN 1329, 1343), and the build
agent builds nothing for the gate. A request file's action `withdraw` is refused by the client and the runner: a
withdrawal is no request, but the client's `--withdraw ID`.

`--withdraw ID` takes a request out of `incoming/` before the runner takes it, by one rename into `done/` (the
runner's own rename of it into `active/` cannot also succeed), writes its answer, outcome `withdrawn` and who withdrew
it, and removes its payload; nothing of it was done, and `--wait-id ID` then reads that answer and ends with status
4. `--withdraw` itself answers status 0.
A request in flight (`active/`), one already answered and an id the queue does not hold are refused with that state,
and a request of another package with both branches named (status 2); with `SGCL_BUILD_SEAT_COORDINATOR=1` any
waiting request is withdrawn, the answer naming the coordinator. A request a stopped runner put back into `incoming/`
waits again and can be withdrawn.

The client waits for the answer in one blocking wait of at most `--wait` seconds (900) and prints its summary: the
composition (the tip, the base, the package's files, those removed), the directory and whether it was made or remade,
the notes, one line per step with the units compiled and the compilers' CPU, a check's summary line and first
findings, the hand-over directory and, per program, the command that runs it and its packed debug information. Its
exit status is 0 for an answer that is ok, 1 for a failed one, 2 for a refused or malformed request, 3 when the wait
ended first (the request stays queued, and `--wait-id ID` waits again), 4 for a request withdrawn before it was served
(nothing done, by `--withdraw`: a script that reads the status alone tells it from a refusal).

`--hold`, `--release`, `--remake` and `--priority` stop, start, cost or delay every package's builds, so the client
gives them only with `SGCL_BUILD_SEAT_COORDINATOR=1` in its environment, which the coordinator's session sets, and
refuses their fields in a `--json` file the same way: a guard against a mistake, an agent's command copied with the
wrong flag, not against intent. The runner does not ask who wrote a request, and
anyone who can write the queue directory can hold it.

## What it does not cover

- The lints that start no compiler, the tools' script tests that start none and the Go side of a measurement: the
  package's own (above).
- A worktree's header that is not the composition's: the patch of `layout_asserts` is made against the header as the
  request laid it, which for a header the package does not change is the directory's tip's; where the tip changed that
  header since the package's base, the patch may not apply to the worktree (`git apply` refuses it whole) until the
  agent merges `conservative-stack`.
- A header that reaches a changed one only through an include by a macro, or through a file outside `sgcl/`: the
  header budget's selection reads the `#include` lines' text, as the tool reads its own include graph, and does not
  select it; its row is read by the next change that reaches it by text, or by the whole table at the stage close.
  The same text reading decides which headers a change leaves unreached (named, so the tool's rule "no public header
  includes it" reads them); an include the text does not show is not followed there either.
- A header under `detail/` that clang does not read alone and its module's umbrella does not include: `inline_audit`
  answers it not read (red, the umbrella named), since no list holds its bodies.
- The compiler of `inline_audit`: the tool starts the `clang++` of the runner's `PATH`, whatever the preset; the seat
  passes it nothing.
- The memo of `gcc_check` as a record: it is the seat's working store, one for every package, never listed by `--list`
  nor removed by a drop; the tool prunes it.
- Untracked files of a worktree that are not ignored: they are the package's files and enter its set (a note, a core
  dump, a trace), and `--verify` against the package's commit then names them too many. The `.gitignore` keeps out
  what tools leave (`__pycache__/`, `.DS_Store`); anything else the agent removes or ignores.
- A submodule change: refused by the client, never built (the directories' submodules come from the seat's
  checkout).
- A forged answer: `--verify` reads the answer file as written, and anyone who can write the queue can write one.
- A file the tip changed and the package changed too, its content not the tip's: refused until the agent merges the
  tip and the coordinator remakes the directory, also where the two changes would merge without a conflict; only
  `DESIGN.md` is merged (above), and it still refuses on a conflict, which two entries inserted at the same place make
  (about one in four of the packages' merges of the tip where both sides had changed it, by the history of 2026-11-14
  to 2026-11-21).
- The tip as it is now, in a package's build: a directory builds over the tip it was made at until the coordinator
  remakes it; the answer names both tips when they differ, and the gate asks with `--remake`.
- A package's directory as a record of what was built: it is the seat's working place; the answer's `composition`
  (the tip and the files, blob by blob) and `--verify` are the record.
- The memo of `rules_lint` as a record: like `gcc_check`'s, the seat's working store, never listed nor removed by a
  drop; the tool keeps it.
- A configuration of `all` the build graph does not show as a build of the library beside its tables (a target that
  links no `NAME`/`NAME_tables` pair): it goes with the main configuration, and the step `nothing of all left` holds
  that the pieces covered `all` whatever their grouping.
- A request for `all` across a move of the tip: its configurations are read once, from its composition; its pieces
  are laid at the package's directory's tip like any request, with the request's files and base fixed when it was
  made, so only a remake of the directory between the pieces makes a piece refuse (or fails the step `nothing of all
  left`, naming the remake); a piece refused cancels the rest.
- A check against the branch's merge base: the seat's base is the directory's tip, so the check reads what the
  package brings to that tip. A file the tip changed since the branch was cut, and the package did not, is not read.
- A ctest entry needing a target its command does not name, nor a list file it names (a fixture, a file a script
  finds by itself): the seat builds only what the command and its list files name; such a target goes in the same
  request as `--target`. A build the entry starts
  itself takes no build slot (`--wrapper`).
- The compile time of a unit with its precompiled header, or with the rules lint plugin: both are left out of the
  measured command.
- Holding the queue, remaking a directory or going first against intent: the client's guard stops a mistake only.
- A lint package's own plugin: never loaded by the seat's builds (above).
- A helper a test program reaches by a path its build files do not list and that is not compiled in (built from
  pieces at run time): the seat cannot see it and hands the program over without it; the program then starts it from
  the build path, which holds another directory by then. Every helper path of `tests/` goes through
  `tests/helper_path.h`, so a new one is listed where it is defined.
- Libraries of the build directory a handed-over copy links: pointed at its helpers on macOS only; elsewhere such a
  program is refused, not handed over.
- Debug information outside macOS: an ELF program carries its DWARF itself, and nothing is packed; split DWARF
  (`-gsplit-dwarf`, whose `.dwo` files lie in the build directory) is not handled and no preset uses it.
- A reader that answers a program's UUID from a cache of its own (`atos`): what it read of a copy before the hand-over
  packed its dSYM, or of the program in place, it keeps.
- A program other than a test program run without the hand-over's variables: only the programs that include
  `tests/source_root.h` or `tests/helper_path.h` carry the guard; a benchmark run away from its build reads what it
  compiled in.
- The scan of an ELF program leaves out its sections that are not loaded; it is written from the format and checked
  on an ELF object only, never on an ELF system.
- A process a run started that left its process group (`setsid`) outlives the run's cap, a stop and the rename back.
- Two requests at once: the seat serves one at a time, under its one build path.
- Linux and Windows: the clone (`cp -a --reflink=always`, falling back to `cp -a` where the probe at the start finds
  no reflink; on Windows `shutil.copytree`, a full copy unless the volume block-clones by itself, a ReFS Dev Drive) and
  the guard's path of the running program (`/proc/self/exe`; `_get_wpgmptr`) are written from the platforms'
  documentation and untested. The runner itself needs `fcntl` and POSIX process groups and does not start on Windows;
  there a job object would take the groups' place, and a directory holding a running program cannot be renamed.
- The base's build of a configuration at a tip whose build fails: the directory is made from it all the same, with a
  note and `base_built` false, and its request builds what the base lacks; the base follows again at the next directory
  made of that configuration.
- A target the tip has and that fails to build at the tip, asked by one request: the base's follow fails while that
  target is asked, never records it, and the next follow without it builds the rest.
- A fair share of the queue between packages: requests are served in the order they arrive (the coordinator's
  `--priority` ones first), so a package that asks many times holds the others' requests behind its own.
- A base of a generator other than Ninja: the follow reads the tip's targets with `ninja -t targets`, and a
  configuration without a build graph ninja reads fails its follow (the presets are Ninja's).
- A side A that needs a file of the package outside `benchmarks/` (a header of the library, a helper of `tests/`):
  side A is the tip, so `--measure-file` refuses such a file; what the package changes there is side B's.
- A kept program built by another compiler or other flags than the next measurement's: the key holds the tip, the
  configuration, the program and the `--measure-file` files, not the compiler or the preset's definition, so a
  compiler upgraded between two measurements of one package hands over the copy the earlier compiler built, until a
  remake or a drop removes it.
- Two sets of `--measure-file` files for one program in turn: one program is kept per program, so each turn builds
  its side A again (what changed since the other set, in the tip directory).
- Withdrawing a request in flight: the runner serves it to its end (its caps bound it); `--withdraw` refuses it with
  that state.

## Its test

`tests/tools/build_seat_test.py`, the ctest `build_seat_test`, builds a tiny CMake project of its own in a temporary
directory, with a tip, package branches each checked out in a worktree of its own from which the client asks, the seat's
checkout (its submodule filled), a queue and a builds directory; nothing of the sgcl tree is built. The presets are
`tiny`, `tiny-debug`, `tiny-two` and `tiny-lock`; the cases run in one class, so a case meets the base and the
directories the cases before it left. It checks the order of the queue and one request at a time with the build
directory kept between requests, the base made and built first and the package's directory compiling its own file alone;
what a run left in a directory (an untracked test source the glob would compile, a `__pycache__/`, a changed tracked
file, a tracked directory replaced by a file and another by a link to a directory outside it, a directory left without
write permission) put back and named before the next request, every tracked file back, the outside directory untouched,
an ignored file kept; the time cap; a dead runner's request answered and not run again; a second runner refused; the set
of a worktree (a changed, an added, a removed file, committed or not, an untracked one) built as it stood when the
request was made, an edit after it reaching nothing, its blobs in the seat's store and never the repository, the payload
removed, a file named `"q"` carried with its own blob beside `q`, a name holding a newline refused; a failed build of
one package leaving another's directory compiling nothing; the old-code pair and its verdict, its run's log naming each
test it started (no `--gtest_brief`, package 1540), also over a fix round's previous commit; the A/B sides; the hold and its release; a result never half written; the fuzz harness built, metered
and handed over, the pages building the library and its tables alone in the base's follow, a probe handed over; a
program that reads the tree and starts a helper handed over whole and still reading its own tree and starting its own
helper after another package's request, the old-code pair starting the old helper, a program naming an unlisted helper
refused whole; malformed requests and a package whose presets do not read, all answered by one runner that goes on; a
package changing `tools/rules_lint` built with the tip's plugin, a stop while a request runs and another waits with both
served after the restart, and a tip whose lint changed configuring the base once at the remake; a file the directory's
tip changed since the package's base refused by name, taken once its content is the tip's or the worktree merged the
tip; two packages asked in turn, each compiling nothing of the other's; the tip moving under a package, whose directory
stays at its tip; `--verify` of the store's trees accepting and refusing as above; a drop removing every directory of
the package, its hand-overs and a payload of its own, another package's kept, the base kept, the listing and the status
naming the directories; a reviewer's probe built in a directory of its own and removed, its answer refused by
`--verify`, the author's next request compiling nothing, after a probe that built, one whose build failed and one a dead
runner left; a set moving a submodule pointer refused; the options, `--json` fields and requests of former forms
refused; a request of the tip's own branch building the tip alone. The checks (DESIGN 1311), against stubs of the three
tools that speak their arguments and summary lines; the compile time; ctest entries (DESIGN 1615: a list file of
objects the command names, the object of a library outside `all` built, and a list whose lines are no outputs building
nothing); a helper list a former composition
wrote; the client's guard on the hold; the rules lint over the whole tree in the gate's form, a new finding named first;
a rules-lint error of the build named as one; an empty submodule refused at the start; the launcher stripped. DESIGN
1316: helpers current on a tree that globs its sources (read under the build path, where its build files name it); a
Debug program handed over with its debug information packed and its UUID's, none in Release; a measurement's side A
packed before the package's build; two members of one name; inputs with shell characters. A file the directory holds not
written again; two configurations apart; the checks after another package's; a `--fuzz` request of a harness whose
oracle's header the real `run.sh` finds. `tests/fuzz/run.sh` itself, with LLVM's clang and libFuzzer (skipped without
them): one memory object for two harnesses of a set, nothing compiled or linked again for the same harness or after a
change of a file it does not include, its object and program again after a change of a header it includes, and a library
directory an earlier run configured with Unix Makefiles configured again with Ninja (`--fresh`), with its line. The
later list of DESIGN 1322: a stale worktree entry of the repository kept; a sparse 300 MB file of `--file` refused by
the cap; `--checks` refusing a measurement's and an old code's answer; a header whose name git quotes; the tools' lines
at most 120 wide; a Mach-O string table outside `__LINKEDIT` read.

The form of DESIGN 1343, one case per point: a directory made from the base compiling nothing and configuring nothing,
the base unchanged and the build path empty after (80); the first request's index refresh, a copy laid without it
refused "not uptodate" (81); a request after another package's compiling nothing (82); the tip moving, the directory
staying, the base followed per configuration, a merged package refused naming both tips and the remake, the client's
guard, the remake (84); a runner killed in its lay (the directory's own smudge filter holding git) and one killed right
after the rename, both given back at the next start, and names that disagree stopping it with status 4 (85); a run's
process group left in the build path ended at the start (86); a second configuration a directory of its own (87); a
handed-over program reading its own tree after another package's request (88); the guard, configured on by the seat,
stopping a program run away from its build and passing it inside it and with the variables (89); the other compositions
in directories of their own (DESIGN 1373: side A in the tip directory, the old code in the old one, each laid with its
kind alone, the package's own compiling 0 units after either, a second request handing over the kept side A) (90); a
probe in a directory of its own, the package's untouched (91); the integration refused by the seat and the client, the
pieces' options by the runner (92); the listing, the status, the drop and the free-space bound, a tip directory listed
with what it keeps (93); the migration of the former forms' directories and worktree entries (94); a debug program's
packed dSYM read after the build path held another directory, where the bare copy's debug map meets the other package's
object (95); the follow of an empty queue given up for a request and finished after it (96). Round 1 of the review, each
in a seat of its own that starts with no base: a first request naming no target answered ok, the base recorded built
with the library (97a); a first request for a program only the package adds, the base building the library alone and the
next package's follow ok after the tip moved (97b); a start finding `base.making/` (97c); a stop during the base's
build, nothing recorded built and no directory made, the request served after the restart (97d); two branches of one
directory name, the second refused and its drop keeping the first's directory (97e); every kind of request the client
makes (each option alone, the gate's three checks, an author's round, a target only the package adds and one nobody has,
a remake, a reviewer's probe) as the first request of a configuration, the follow never in the outcome and recorded
built, and no follow at the second request of a kind that names no target (97f); the states of a configuration, a base
at an older tip for a request naming no target, the tip's target and the package's own, a tip that does not build (the
follow kept going and recorded failed, the request ok, the directory made from the base as it stood, the follow tried
again by the next first request and recorded once the tip mends), the record round 0 wrote for a failed follow read as
no build, and a directory older than a merge refused and remade by a request naming no target (97g); the coordinator's
fields in a `--json` file refused without its variable, and `--priority` served first (97h); last, every package's drop
leaving no directory, hand-over or payload (99).

DESIGN 1373, each in a seat of its own, written to fail on the tools before it: a second measurement with an
old-code check between, its side A compiling 0 units and handed over from the kept copy, the package's directory 0
(98a); the first side A of a package that changes a header, made from the base and compiling 0 units (98b); a second
old-code check after one test file changed compiling 1 unit, the first check's units from the base against those from
the package's directory, the package's directory 0 after (98c); a kept program dropped by a changed `--measure-file`
file and by a remake (98d); `--measure-file` refused for a path outside `benchmarks/`, one the set does not hold and
one without `--measure`, by the client and the runner (98e); `--withdraw` of the package's own waiting request, of
another package's, of the coordinator, of an answered one, of one in flight and of an unknown id (98f); a drop
removing the package, tip, old and aside directories (98g); a runner killed while it makes a tip or an old directory
and while it keeps a program, the next start removing what it left and the next requests served (98h); the tip moved
and the base followed it for another package, the package's next side A made from the base past its tip and laid back
at its tip, its program printing that tip's value and kept for the next measurement (98i). Round 1 of the review, on
a tip of 6000 more files whose removal the case catches: a runner killed inside the removal of a kept tree no kept
program names any more, the next start finishing it, the next keep cloning the tree again and the last side A handed
over whole (98j); a runner killed inside the removal of a tip directory, then of an old directory, by a remake at an
unmoved tip, the next start finishing it and the next request making the directory again, whole (98k); a withdrawn
request's waiting client ending with status 4 (98f).

DESIGN 1468, in one seat of their own, with the real tools copied into the tiny project beside a module `tiny` of its
own (`sgcl/tiny.h`, `sgcl/tiny/s.h` with a struct and its layout asserts the real tool wrote at the start, a table of
the header budget, an empty baseline of the GCC check, the two ctest entries in the tree's form): the layout asserts
green after the configure alone, `--verify --checks` refusing the answer for want of the gate's checks, red with the
regenerated lines handed over as a patch (the directory's tree as laid, nothing left beside it), the patch laid in the
worktree and the next request green, and a table naming a type no header defines answered with no verdict (98m); the GCC
check without GCC answered with no verdict, with it green, a second request answered by the memo for every header, and a
header with a warning red, its line in the answer (98n); the header budget of a changed header and the header that
includes it with their rows and budgets, red past a row's lines, a changed row reading its header alone, a change with
no header nor table reading nothing, a line of the table that is no row reading every checked header, and the tool
missing answered with no verdict (98o); the inline audit naming a long body and handing its list over, a header under
`detail/` read through its module's umbrella, a header clang does not read red, a tool exiting with a status it does not
give answered with no verdict, and a change with no header reading nothing (98p).

DESIGN 1524 and 1525, each in a seat of its own, written to fail on the tools before them: a request for `all` split
into two variants and the main configuration, in that order, each piece a single request naming its configuration's
targets and the main one the request's programs, nothing of `all` left after them, the base never asked for `all` and
the next package's follow after a tip move asking the library alone, then the tree losing a variant and gaining another
and the pieces following the graph (98q); another package's request arriving while a piece builds served right after it
and before the next piece (98r); a variant that does not build, the main configuration cancelled and never queued, the
answer naming what was built, failed and cancelled and the hand-over not run, the package's next request ok (98s);
`DESIGN.md` appended by a package and changed at its head by the tip, merged and verified, and changed at the same line
by another package, refused naming the conflict, and an `all` of a package that appends to it answered with `merged` and
its note once (98t); a mark with no finding refused by `--check rules_lint`, the package's file named first, and a mark
over its finding passing (98u); a split request withdrawn through its waiting piece and one answered at its package's
drop, and `"piece"` in a request file refused by the client (98v); an `all` asked with `--priority` whose pieces still
let another package's request in between (98w); the base following the library alone after a request for a test program
(98x); a piece in `done/` without its answer never queued again and answered after the grace (98y); a request of the
same package between two pieces named as the cause (98z); a graph with no main build refused at the split and a custom
target of `all` carried by its name (98za); the mode of `DESIGN.md` merged as git merges it and refused where both sides
change it differently (98zb). It takes about 13 minutes (107 cases: 767 s through the seat on 2026-11-21), and is
skipped without `cmake` or `ninja`. `SGCL_BUILD_SEAT_TEST_TOOLS=<dir>` runs the cases against the tools under
`<dir>/tools/` and `<dir>/tests/fuzz/`, those of another commit.

## See also

- [progress_check](progress_check.md): the `OLDCODE:`, `FUZZ:`, `AB:` and `SIMD:` lines the handed-over programs feed;
  a measured line names its `apple-release` request.
- [rules_lint](rules_lint.md): the plugin the seat's builds load.
