#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The build seat's client (DESIGN 1302, 1303, 1308, 1322, 1343, 1373): an agent asks the seat to build the tip of its
package's directory with its package's files laid over it, and waits for the answer.

  python3 -I tools/build_request.py [--queue DIR] [--branch B] [--repo CHECKOUT] [--tip-ref REF]
      [--revision REV] [--file PATH=FILE ...] --preset P [-j N] [--target T ...]
      [--hand PROGRAM ...] [--fuzz HARNESS ...] [--old-code PROGRAM[:FILTER] [--old-file PATH ...]
      [--old-revision REV] [--old-code-run]] [--measure PROGRAM [--measure-file PATH ...]
      [--case NAME=ARGS ... --field NAME ... [--runs N]]]
      [--test PROGRAM[:FILTER] ...] [--pages PAGE ...] [--probe FILE.cpp ...]
      [--check rules_lint|coro_stack_spill|include_cleaner|layout_asserts|gcc_check|header_budget|inline_audit ...]
      [--compile-time HEADER|UNIT ...]
      [--ctest NAME ...] [--cap SECONDS] [--json REQUEST.json] [--wait SECONDS | --no-wait]
  SGCL_BUILD_SEAT_COORDINATOR=1 python3 -I tools/build_request.py --remake --preset P ... (as a build, the
                                       coordinator's: the package's directory made again from the base first)
  SGCL_BUILD_SEAT_COORDINATOR=1 python3 -I tools/build_request.py --priority ... (a build or a drop, the
                                       coordinator's: served before every request that waits without it)
  python3 -I tools/build_request.py --drop [--branch B] [--no-wait | --wait SECONDS]
  python3 -I tools/build_request.py --verify ANSWER COMMIT [--at-tip] [--checks]
  python3 -I tools/build_request.py --list
  SGCL_BUILD_SEAT_COORDINATOR=1 python3 -I tools/build_request.py --hold --cap SECONDS
                                       (the coordinator's: no build starts until...)
  SGCL_BUILD_SEAT_COORDINATOR=1 python3 -I tools/build_request.py --release ID
                                       (...the hold ID is released, or its cap passes)
  python3 -I tools/build_request.py --wait-id ID [--wait SECONDS]
  python3 -I tools/build_request.py --withdraw ID [--branch B]
  python3 -I tools/build_request.py --status

The queue is --queue, else $SGCL_BUILD_SEAT_QUEUE. A REQUEST CARRIES FILES, NOT A COMMIT (DESIGN 1319, 1322): the client
makes the set from the working directory's worktree against the package's base, the merge base of its HEAD with the tip
(--tip-ref, conservative-stack): every file changed, added or removed since the base, committed or not, tracked or new;
ignored files never (build directories among them). A set that changes a submodule pointer is refused by name (the seat
fills a directory's submodules from its checkout and builds no submodule change); so is a file name holding a control
character, and a request made while a merge is in progress and not committed (MERGE_HEAD: the base moves only with the
committed merge). It snapshots the files' contents as git blobs into <queue>/payload/<id>/objects (git hash-object -w
--stdin-paths under GIT_OBJECT_DIRECTORY, each path C-quoted: the blobs `git add` would make), so that an edit after the
request does not reach it, and the request names the base and per file its path, mode and blob, or that it is removed.
The package is the worktree's branch (--branch otherwise). A request made in a checkout of the tip's own branch
carries an empty set: the tip as committed, nothing of what the checkout holds uncommitted; its hand-over is kept as any
package's, until its age or a --drop. A set larger than SET_BYTES_MAX, the files --file lays counted with it, is
refused with its largest files named. The seat lays the files over the tip of the package's directory of the request's
configuration (DESIGN 1343: made from the seat's base at the package's first request of that configuration, renamed to
the seat's one build path for each request, never following the tip; only the files whose content differs written),
builds there, and answers with that tip and the set it built, blob by blob. A request whose base is not in that tip
(the package merged conservative-stack since its directory was made) is refused, naming both: the coordinator remakes
the directory (--remake, the merge gate at its step 5b). A file the directory's tip changed since the base too is
refused by name: merge conservative-stack, commit the merge, and ask the coordinator for the remake.

--file PATH=FILE lays FILE, from anywhere, at PATH over the set (a reviewer's changed file from its scratch directory;
a relative FILE is read from the working directory). --revision REV takes the set of a committed revision instead of the
worktree: its difference against its merge base with the tip (the package's branch for a reviewer, who has no worktree
of it: the branch as committed, never the author's uncommitted files). A request with --revision or --file is a
reviewer's probe ("review_probe", DESIGN 1329): built in a directory made from the package's for the request and
removed after it, the package's own directory untouched; --verify never takes its answer for the package's. A
reviewer runs this tool of the main checkout, from the main checkout: --repo MAIN --revision BRANCH
--file PATH=/ABSOLUTE/FILE ... --preset P -j N and what to build.

THE SEAT BUILDS; THE REQUESTER RUNS (DESIGN 1308). What a request builds is handed over whole in the request's own
directory, <queue>/handover/<id>/, which no later request changes: the program, the helpers it starts or loads (the list
its build files keep, tests/helpers/<program>.txt of the build directory), the libraries of the build directory they
link, and a copy of the tree they were built from (all clones of the files). --hand PROGRAM (a test program, a
benchmark); --old-code PROGRAM: the package's test files (those of the set under tests/, or --old-file) built over the
tip alone, or with --old-revision REV over the tip with the files of REV (a fix round's previous commit), old_PROGRAM
with its own helpers and tree, beside new_PROGRAM of the package's composition; --measure PROGRAM: side A (the tip
alone, or with the package's benchmark sources --measure-file names: files of the set under benchmarks/, nothing
else) and side B (with the package's files), A_PROGRAM and B_PROGRAM; --fuzz HARNESS: the harness built by
tests/fuzz/run.sh's build step, <name>_fuzz, run as SGCL_FUZZ_BINARY=<it> sh tests/fuzz/run.sh HARNESS SECONDS; --probe
FILE.cpp: one source compiled against the package's library. The requester then runs them, as often and with what
filters it needs, outside the queue; the answer prints, per program, the command that runs it: in its tree copy, with
SGCL_TEST_SOURCE_DIR (the tree copy) and SGCL_TEST_HELPER_DIR (its helpers), which the tests read before what their
build compiled in; a test program of the seat's build run without them anywhere but where it was built stops at its
start with a line that says so (tests/seat_guard.h), and a program whose debug map names objects gets its debug
information packed beside it (<program>.dSYM). The seat can still run a test itself (--test), the pages' programs
(--pages, pages under docs/: the library and its tables built, nothing else), the A/B cases (--case, --field) and the
old-code verdict (--old-code-run).

--check NAME runs one of the merge gate's checks that read a build directory (rules_lint --changed, coro_stack_spill,
include_cleaner --changed) in its preset's, with the files the request laid, the package's own script and baseline; the
answer gives its exit status, its counts, what it read (units, objects, files: "nothing to read" apart from 0 findings)
and the path of its full output in the hand-over directory. --check also runs the author's four checks before READY
that start a compiler over the tree's headers, none of them the gate's (DESIGN 1468): layout_asserts (--check, with the
compiler and flags of the ctest layout_asserts_check; out of date, the regenerated asserts handed over as a patch to
lay with git apply in the worktree), gcc_check (every public header with GCC, a memo of the seat's answering what a
former run read), header_budget (the rows of the headers the change reaches, with the compiler of the ctest
header_budget) and inline_audit (each changed header of sgcl/, the bodies RULES section 5 asks a reason for named); a
run that gives no verdict of the tool's is not passed. --compile-time HEADER or UNIT gives the figures of the
COMPILE: line (the compiler's CPU and -ftime-trace's frontend and backend, on the tip alone and on the package's
composition, twice each, in one series). --ctest NAME builds what a ctest entry of the composition names and runs it
there (the install test, shared_exports, the abi_mix cases). A request that names nothing to build or run is refused:
the seat never builds every target unasked.

--drop removes what the package owns (DESIGN 1343): its directories of every configuration, its hand-over directories
and the payloads of its answered requests (the merge gate at a package's end, step 13). It is a request like any other:
it waits in the queue behind the request in flight and every request ahead of it (each bounded by its caps), then takes
about a second; the client waits for it up to --wait (900 s; status 0 done, 1 failed, 2 refused, 3 the wait ended with
the drop still queued), or not at all with --no-wait (status 0: queued, not done), and the drop is served all the same.
--list prints what the seat holds: the base and every directory with the sizes `du` counts (a clone counts whole), its
tip and what it holds; per package its hand-over directories. --status: the build path and whose directory it holds, the
base's configurations, the directories, the requests in flight and waiting. --verify ANSWER COMMIT decides whether an
answer built exactly COMMIT on the answer's tip: the tree the answer laid (composition.tree) must be the tree git
merge-tree makes of the answer's tip and COMMIT, submodule pointers included; each difference is named (a file that
differs, one missing, one too many). ANSWER is a request id, read from the queue's results, or a file when it holds a
path separator or ends in .json. With --at-tip the answer's tip must also be the tip now; with --checks the answer must
also be the gate's: outcome ok, no run that builds another composition beside the package's (old code, an A/B's side A,
a compile time's tip alone), and the steps check rules_lint, check coro_stack_spill and check include_cleaner present
and ok. Status 0 when it is, 1 when not, 2 for an answer or commit that does not read. --verify trusts the answer file
as written: the queue's directories are every agent's to write. --hold, the coordinator's, holds the queue: it runs
nothing, and no build starts until --release names it or its --cap passes. The client refuses --hold, --release,
--remake and --priority unless SGCL_BUILD_SEAT_COORDINATOR=1 is set, and so a --json file holding "remake",
"priority" or the action "hold": a
guard against a mistake (an agent's command copied with the wrong flag), not against intent; the runner does not check
who wrote a request. --json adds the runs of a request file of tools/build_seat.py's form (and takes its other fields
where no flag gives them).

--remake, the coordinator's (the same guard), with a build of a package's own files: the package's directories of the
request's configuration (its own, its tip, old and aside directories, a probe's) are removed, the seat's base follows
the tip, the package's own directory is made again from it (the others when a request needs them); then the request is
served. The merge gate asks with it at its step 5b, the package's branch having just
merged the tip. --integration, the form of DESIGN 1335, is gone: the build agent builds nothing for the gate.

The request is written whole into <queue>/incoming/<id>.json (a temporary name, then a rename), after its payload;
the id begins with the time in nanoseconds, so the seat serves requests in the order they arrive, the requests of
--priority (the coordinator's, the merge gate's) before every one without it. The client then
waits in one blocking wait of at most --wait seconds (900 by default; RULES §10: one wait with a cap) for
<queue>/results/<id>.json, and prints the result's summary: the composition (the tip, the base, the files), one line
per step (ok or FAIL, exit code, seconds; for a build the units compiled and the compilers' user and sys CPU), the
failing lines, the paths of the full logs.

THE OTHER COMPOSITIONS (DESIGN 1373). Side A of --measure is built in the package's tip directory, made from the
seat's base by clones and laid only with the tip (and --measure-file's files): a program built there is kept, under the
directory's tip, the configuration, the program and the blobs of those files, and a later measurement hands the kept
copy over without compiling a unit ("kept" in the answer). The old code (--old-code) is built in the package's old
directory, made from the base too and laid only with old-code compositions, kept between requests and rounds, so a
second check compiles what changed since the first. A compile time's tip alone is laid in the aside directory, made
from the package's. The package's own directory is laid only with its own composition: none of these leaves it a unit
to compile again. A --remake or a follow of the base drops every kind with the package's directory; a drop removes them
all.

--withdraw ID removes a request of this worktree's package (or --branch's) that still waits in incoming/: it is
answered "withdrawn", nothing done (--withdraw's status 0; a client waiting for that request, or a later --wait-id of
it, ends with status 4). A request in flight or already answered is refused with its state, and so is another
package's (status 2); the coordinator (SGCL_BUILD_SEAT_COORDINATOR=1) may withdraw any waiting request.

Gone with DESIGN 1322, each refused with a word of why, as an option and as a field of a --json file ("commit",
"alone", "action": "withdraw"): --commit (the seat builds files; --revision builds a committed revision's), --alone
(every request is the tip and one package's files), the action "withdraw" (a withdrawal is the client's --withdraw ID,
no request). --scratch, round 0's separate copy of a reviewer's probe, --integration and --phase (DESIGN 1343) are
refused the same way.

Exit status: 0 the request's outcome is ok; 1 failed; 2 refused, or a bad request or setup; 3 the wait ended
before the answer (the request stays queued: `--wait-id ID` waits again); 4 the request was withdrawn before it was
served (--withdraw: nothing done). --withdraw ID itself answers 0 when it withdrew the request and 2 when it refused.
"""
import json
import os
import shlex
import shutil
import stat
import subprocess
import sys
import time

sys.dont_write_bytecode = True   # no tools/__pycache__ in the caller's checkout
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_seat  # noqa: E402

# set to 1 by the coordinator's session for --hold and --release (DESIGN 1311): a guard against a mistake only
COORDINATOR_ENV = 'SGCL_BUILD_SEAT_COORDINATOR'
# the largest set a request carries: a worktree's stray files (a core dump, a trace) are named, not sent
SET_BYTES_MAX = 256 << 20
# a check's findings the summary prints; the result keeps up to 60 lines, the output file all (DESIGN 1316)
CHECK_FINDINGS_SHOWN = 20
GONE = {
    '--commit': 'the seat builds files, not a commit (DESIGN 1322): the set comes from your worktree; '
                '--revision REV takes a committed revision\'s',
    '--alone': 'every request is the tip and this package\'s files alone now (DESIGN 1322): drop --alone',
    '--scratch': 'a reviewer\'s probe builds in a directory made from the package\'s (DESIGN 1343): --revision '
                 'BRANCH --file PATH=FILE, without --scratch',
    '--integration': 'the build agent builds nothing for the gate (DESIGN 1343): the integration request left it '
                     'with the form of 1335',
    '--phase': 'it belonged to --integration, which the build agent no longer serves (DESIGN 1343)',
}
# the fields of a --json file of the former forms, each refused with its word
FORMER_FIELDS = {'commit': GONE['--commit'], 'alone': GONE['--alone'],
                 'action "withdraw"': 'a withdrawal is no request: --withdraw ID removes a request still waiting '
                                      'in the queue (DESIGN 1373)'}


class Fail(Exception):
    pass


def git(cwd, *args, env=None, data=None):
    r = subprocess.run(['git', '-C', cwd] + list(args), capture_output=True, text=True,
                       env=build_seat.git_env(env), input=data)
    if r.returncode != 0:
        raise Fail('git %s: %s' % (' '.join(args[:4]), r.stderr.strip()[:500]))
    return r.stdout


def names(d):
    """The sorted entries of a queue directory; none where the runner has not made it yet (a queue no runner served)."""
    return sorted(os.listdir(d)) if os.path.isdir(d) else []


def full_commit(repo, rev):
    return git(repo, 'rev-parse', '--verify', rev + '^{commit}').strip()


def split_spec(spec, default=None):
    name, _, rest = spec.partition(':')
    return name, (rest if rest else default)


def entries_of(repo, rev):
    """{path: (mode, blob)} of every file of a commit's tree (git ls-tree -r)."""
    out = {}
    for line in git(repo, 'ls-tree', '-r', '-z', '--full-tree', rev).split('\0'):
        if line:
            head, path = line.split('\t', 1)
            mode, _, sha = head.split(' ')
            out[path] = (mode, sha)
    return out


def link_changes(repo, *diff):
    """[(path, old id, new id)] of the submodule pointers (gitlinks) a raw git diff (diff-tree or diff-index) changes,
    added or removed; an id of zeros where there is none."""
    out = git(repo, *diff, '-r', '-z', '--no-renames', '--no-abbrev').split('\0')
    found = []
    for i in range(0, len(out) - 1, 2):
        head, path = out[i], out[i + 1]
        if not head.startswith(':'):
            break
        old_mode, new_mode, old, new = head[1:].split(' ')[:4]
        if build_seat.GITLINK in (old_mode, new_mode):
            found.append((path, old, new))
    return found


def refuse_link_changes(changes, whose):
    """A set never changes a submodule pointer, and never drops one without a word (DESIGN 1322 round 1): the seat
    fills a copy's submodules from its checkout, so a pointer the package moves would not be what was built."""
    if changes:
        raise Fail('%s changes the submodule pointer of %s: the seat builds no submodule change (it fills a copy\'s '
                   'submodules from its checkout); the coordinator moves a submodule on conservative-stack. Put it '
                   'back (git checkout <base> -- PATH, and commit) and ask again' % (whose, ', '.join(
                       '%s (base %s, yours %s)' % (p, a[:12], b[:12]) for p, a, b in changes)))


def stdin_path(path):
    """A path as git hash-object --stdin-paths reads it: C-quoted, so that a name beginning with a double quote is
    not read as a quoted one (DESIGN 1322 round 1). Control characters never reach it (tree_path_ok)."""
    return '"' + path.replace('\\', '\\\\').replace('"', '\\"') + '"'


def check_set_size(sizes, what):
    """A set of {name: bytes} no larger than SET_BYTES_MAX, else refused with its largest files named."""
    total = sum(sizes.values())
    if total > SET_BYTES_MAX:
        big = sorted(sizes, key=lambda p: -sizes[p])[:5]
        raise Fail('%s hold %d MB, more than the %d MB a request carries; the largest: %s (remove them, or ignore '
                   'them in .gitignore)' % (what, total >> 20, SET_BYTES_MAX >> 20, ', '.join(
                       '%s %d MB' % (p, sizes[p] >> 20) for p in big)))


def worktree_set(top, base, objects, outside=None):
    """The set of the worktree at top against base: {path: file}, the contents of what it lays written as blobs into
    the object directory objects; and per path whether it is committed (the worktree's HEAD holds it so). outside:
    the sizes of the files --file lays, counted with the set's."""
    env = dict(os.environ, GIT_OBJECT_DIRECTORY=objects)
    env.pop('GIT_ALTERNATE_OBJECT_DIRECTORIES', None)
    tracked = [p for p in git(top, 'diff', '--name-only', '--no-renames', '-z', base).split('\0') if p]
    new = [p for p in git(top, 'ls-files', '--others', '--exclude-standard', '-z').split('\0') if p]
    at_base = entries_of(top, base)
    links = {p for p, (m, _) in at_base.items() if m == build_seat.GITLINK}
    links |= {line.split('\t', 1)[1] for line in git(top, 'ls-files', '-s', '-z').split('\0')
              if line.startswith(build_seat.GITLINK + ' ')}
    refuse_link_changes(link_changes(top, 'diff-tree', base, 'HEAD') + link_changes(top, 'diff-index', '--cached',
                                                                                     base), 'the worktree %s' % top)
    paths = sorted(p for p in set(tracked) | set(new)
                   if not any(p == l or p.startswith(l + '/') for l in links))
    bad = [p for p in paths if not build_seat.tree_path_ok(p)]
    if bad:
        raise Fail('the worktree %s holds file names no request carries (a control character, a component .git): %s; '
                   'rename or remove them' % (top, ', '.join(repr(p) for p in bad[:10])))
    regular, symlinks, gone, sizes = [], [], [], {}
    for p in paths:
        full = os.path.join(top, p)
        try:
            st = os.lstat(full)
        except FileNotFoundError:
            gone.append(p)
            continue
        if stat.S_ISLNK(st.st_mode):
            symlinks.append(p)
        elif stat.S_ISREG(st.st_mode):
            regular.append((p, '100755' if st.st_mode & 0o100 else '100644'))
            sizes[p] = st.st_size
        else:
            gone.append(p)   # a directory where the base has a file: the file is removed, its new files listed apart
    check_set_size(dict(sizes, **(outside or {})), 'the set of %s and the files of --file' % top if outside else
                   'the set of %s' % top)
    files = {}
    if regular:
        os.makedirs(objects, exist_ok=True)
        ids = git(top, 'hash-object', '-w', '--stdin-paths', env=env,
                  data=''.join(stdin_path(p) + '\n' for p, _ in regular)).split()
        if len(ids) != len(regular):
            raise Fail('git hash-object gave %d blobs for %d files' % (len(ids), len(regular)))
        for (p, mode), sha in zip(regular, ids):
            files[p] = {'path': p, 'mode': mode, 'blob': sha}
    for p in symlinks:
        os.makedirs(objects, exist_ok=True)
        sha = git(top, 'hash-object', '-w', '--stdin', env=env, data=os.readlink(os.path.join(top, p))).strip()
        files[p] = {'path': p, 'mode': '120000', 'blob': sha}
    for p in gone:
        if p in at_base:
            files[p] = {'path': p, 'removed': True}
    # what the base holds as it is (a file touched and put back, an untracked copy of a base file) is no change
    for p in [p for p, e in files.items() if build_seat.entry_state(e) == at_base.get(p)]:
        del files[p]
    at_head = entries_of(top, 'HEAD')
    committed = {p: build_seat.entry_state(e) == at_head.get(p) for p, e in files.items()}
    return files, committed, set(new)


def revision_set(repo, rev, base):
    refuse_link_changes(link_changes(repo, 'diff-tree', base, rev), 'the revision %s' % rev[:12])
    return {p: build_seat.file_entry(p, c) for p, c in build_seat.diff_tree(repo, base, rev).items()}


def time_alone(row):
    """Whether a failed row of the header budget is over its milliseconds with its lines inside their budget."""
    def number(v):
        try:
            return int(v)
        except (TypeError, ValueError):
            return None
    lines, ms, bl, bm = (number(row.get(k)) for k in ('lines', 'ms', 'budget_lines', 'budget_ms'))
    return None not in (ms, bm) and ms > bm and (lines is None or bl is None or lines <= bl)


def summary(result):
    lines = ['seat result %s: %s (branch %s, preset %s, J %s%s%s%s)' % (
        result.get('id'), result.get('outcome', '?').upper(), result.get('branch'), result.get('preset'),
        result.get('jobs'), ', a reviewer\'s probe' if result.get('review_probe') else '',
        ', remade' if result.get('remake') else '', ', priority' if result.get('priority') else '')]
    if result.get('reason'):
        lines.append('  reason: %s' % result['reason'])
    remade = result.get('remade')
    if remade:
        lines.append('  remade: %d director%s removed (the old tip %s), made again from the base' % (
            len(remade.get('removed', [])), 'y' if len(remade.get('removed', [])) == 1 else 'ies',
            (remade.get('old_tip') or 'none')[:12]))
    made = result.get('directory_made')
    if made:
        lines.append('  directory made: %s from the base at %s, %.1f s (%s)' % (
            made['dir'], (made.get('tip') or '')[:12], made.get('seconds') or 0, made.get('copy_mode')))
    for m in result.get('directories_made', []):
        lines.append('  directory made: %s from %s%s, %.1f s' % (
            m['dir'], m['from'], ' at %s' % m['from_tip'][:12] if m.get('from_tip') else '', m.get('seconds') or 0))
    comp = result.get('composition')
    if comp:
        files = comp.get('files', [])
        removed = sum(1 for f in files if f.get('removed'))
        lines.append('  built: the tip %s with %d file(s) of %s (%d removed; base %s; the tree %s) in %s' % (
            comp['tip'][:12], len(files), comp.get('package'), removed, (comp.get('base') or '')[:12],
            (comp.get('tree') or '')[:12], comp.get('directory')))
        if comp.get('plugin'):
            lines.append('  rules lint plugin: the tip\'s (tools/rules_lint tree %s)'
                         % comp['plugin']['source_tree'][:12])
        for key, what in (('tip_side', 'side A'), ('old_side', 'the old code'), ('aside', 'the compile time')):
            if comp.get(key):
                lines.append('  %s in %s' % (what, comp[key]))
    split = result.get('split')
    if isinstance(split, dict):
        # a request for all, split by the seat into its configurations, each served as a single request among the
        # other packages' (DESIGN 1525)
        lines.append('  %s in %d configuration(s), the main one last: built %s; failed %s; cancelled %s' % (
            build_seat.ALL_TARGET, len(split.get('configurations', [])), ', '.join(split.get('built') or []) or
            'none', split.get('failed') or 'none', ', '.join(split.get('cancelled') or []) or 'none'))
        for p in result.get('pieces', []):
            waited = (p.get('started') or 0) - (p.get('queued') or 0)
            lines.append('    %s: %s, request %s, waited %.0f s, %s units' % (
                p.get('configuration'), p.get('outcome'), p.get('id'), max(waited, 0), p.get('units')))
    piece = result.get('piece')
    if isinstance(piece, dict):
        lines.append('  a piece of %s: the configuration %s, %d of %d; its request %s answers once every piece is' % (
            build_seat.ALL_TARGET, piece.get('configuration'), piece.get('index', 0) + 1, piece.get('count', 0),
            piece.get('of')))
    for m in result.get('merged', []):
        lines.append('  merged with the tip\'s: %s (the tip\'s blob %s, the package\'s %s, the merge %s)' % (
            m['path'], m['theirs'][:12], m['mine'][:12], m['blob'][:12]))
    for n in result.get('notes', []):
        lines.append('  %s' % n)
    for d in result.get('removed', []):
        lines.append('  removed: %s' % d)
    ho = result.get('handover')
    if ho:
        lines.append('  handed over in %s: %s' % (ho['dir'], ', '.join(sorted(ho['programs'])) or
                                                   'no program (the checks\' outputs)'))
        for name, prog in sorted(ho['programs'].items()):
            if prog.get('command'):
                lines.append('  run %s (built from the tree %s): %s' % (name, (prog.get('from') or '')[:12],
                                                                         prog['command']))
            for p in (prog.get('debug_info') or {}).get('packed', []):
                lines.append('    its debug information packed: %s (%s, %d objects of its debug map)' % (
                    p['dsym'], p['from'], p['objects']))
    for s in result.get('steps', []):
        # a check with nothing to read ran no tool: said so, never "exit None" (the coordinator's reading of a trial)
        ran = 'nothing to read, no run' if s.get('nothing_to_read') else 'exit %s' % s.get('exit')
        head = '  [%s] %s%s: %s, %.1f s%s' % ('ok' if s.get('ok') else 'FAIL',
                                             '%s: ' % s['configuration'] if s.get('configuration') else '',
                                             s.get('name'), ran, s.get('seconds') or 0.0,
                                             ', TIMEOUT' if s.get('timed_out') else '')
        lines.append(head)
        if s.get('name') == build_seat.SIDE_A and 'kept' in s:
            lines.append('      side A%s: kept, handed over without a build: %s; built: %s' % (
                ' with %s' % ', '.join(s['files']) if s.get('files') else '', ', '.join(s.get('kept') or []) or
                'none', ', '.join(s.get('built') or []) or 'none'))
        if s.get('kind') == 'build' and s.get('configure_only'):
            lines.append('      %s; configure only: no run of this request builds a target' % s.get('configure'))
        elif s.get('kind') in ('build', 'follow'):
            lines.append('      %s; %s units compiled, compilers %.1f s user %.1f s sys; %s links %.1f s user; '
                         'the whole build %s s user %s s sys; load %s -> %s' % (
                             s.get('configure'), s.get('units'), s.get('compile_user') or 0, s.get('compile_sys') or 0,
                             s.get('links'), s.get('link_user') or 0, s.get('total_user'), s.get('total_sys'),
                             s.get('load_start'), s.get('load_end')))
            if s.get('kind') == 'follow':
                lines.append('      the base followed %s -> %s before the directory was made from it%s' % (
                    (s.get('from_tip') or 'nothing')[:12], (s.get('tip') or '')[:12],
                    ' (the base made)' if s.get('base_made') else ''))
        if s.get('verdict'):
            lines.append('      %s' % s['verdict'])
        if s.get('kind') == 'fuzz':
            lines.append('      its library build: %s units, compilers %.1f s user %.1f s sys' % (
                s.get('units'), s.get('compile_user') or 0, s.get('compile_sys') or 0))
            if s.get('run_with'):
                lines.append('      run: %s' % s['run_with'])
        if s.get('kind') == 'measure':
            for c in s.get('cases', []):
                lines.append('      case %s: B/A %s' % (c['name'], json.dumps(c['ratio_B_over_A'])))
        if s.get('kind') == 'check':
            if s.get('nothing_to_read'):
                read = 'read nothing (%s)' % (s.get('summary') or '')
            elif s.get('read') is not None:
                read = '%s %s read%s' % (s['read'], s.get('reads', ''), ' (%s)' % s['read_kinds']
                                         if s.get('read_kinds') else '')
            else:
                read = 'no summary line'
            lines.append('      %s; counts %s; its own %s (blob %s), base %s' % (
                read, json.dumps(s.get('counts', {}), sort_keys=True), s.get('tool'), (s.get('tool_blob') or '')[:12],
                (s.get('base') or '')[:12]))
            if s.get('summary') and not s.get('nothing_to_read'):
                lines.append('      its summary: %s' % s['summary'])
            if s.get('cpu_user') is not None:
                lines.append('      its runs: %s s user %s s sys' % (s['cpu_user'], s.get('cpu_sys')))
            if s.get('form'):
                lines.append('      %s (%s); its rows: %s' % (s['form'], s.get('memo'), s.get('lint_rows')))
            if 'refused' in s:
                lines.append('      what the gate refuses: %d in the package\'s files, %d elsewhere in the tree' % (
                    s.get('refused_in_change', 0), s.get('refused_elsewhere', 0)))
            for sel in s.get('selection', [])[:8]:
                lines.append('      %s' % sel)
            if s.get('skipped'):
                lines.append('      %s' % s['skipped'])
            if s.get('compiler'):
                lines.append('      compiler: %s (%s)' % (s['compiler'], s.get('compiler_from') or 'the tool\'s own'))
            # the failing rows first, a row over its milliseconds with its lines inside marked so: what an author needs
            # to tell a row a load slowed from one the change grew (review of round 0, M5)
            rows = sorted(s.get('rows', []), key=lambda r: not r.get('fail'))
            for r in rows[:max(20, sum(1 for r in rows if r.get('fail')))]:
                lines.append('      row %s: %s lines (budget %s), %s ms (budget %s)%s' % (
                    r['header'], r['lines'], r.get('budget_lines') or '-', r['ms'], r.get('budget_ms') or '-',
                    (', FAIL on time alone' if time_alone(r) else ', FAIL') if r.get('fail') else ''))
            if len(rows) > 20 and len(rows) > sum(1 for r in rows if r.get('fail')):
                lines.append('      (%d rows in all; every row in the answer\'s rows)' % len(rows))
            if s.get('patch'):
                lines.append('      the regenerated asserts of %s: %s; lay them: %s' % (
                    ', '.join(s.get('patch_headers', [])), s['patch'], s.get('lay_with')))
            if s.get('patch_error'):
                lines.append('      no patch: %s' % s['patch_error'])
            if s.get('lists'):
                lines.append('      lists: %s' % s['lists'])
            lines.append('      output: %s' % s.get('output'))
        if s.get('kind') == 'split':
            for c in s.get('configurations', []):
                lines.append('      configuration %s: %d target(s)%s' % (c['configuration'], c['targets'],
                                                                      ', the main one, last' if c['main'] else ''))
        if s.get('kind') == 'compile_time':
            for src, sides in sorted(s.get('sources', {}).items()):
                lines.append('      %s' % sides.get('line'))
        if s.get('kind') == 'ctest':
            lines.append('      %s: %s; built first: %s; ctest\'s own build %s units' % (
                s.get('test'), 'passed' if s.get('passed') else 'not passed', ', '.join(s.get('built', [])) or
                'nothing', (s.get('inner_build') or {}).get('units')))
            if not s.get('ok'):
                for t in s.get('tail', [])[-15:]:
                    lines.append('      > %s' % t)
        failing = s.get('failing', [])
        shown = failing[:CHECK_FINDINGS_SHOWN] if s.get('kind') == 'check' else failing
        for f in shown:
            lines.append('      | %s' % f)
        if len(shown) < len(failing):
            lines.append('      | ... %d more failing lines in the result and the output' % (len(failing) - len(shown)))
        if s.get('log') and s.get('log') != s.get('output'):
            lines.append('      log: %s' % s['log'])
    return '\n'.join(lines)


def outcome_status(result):
    """The client's status for an answer: 0 ok, 1 failed, 4 withdrawn (nothing done, by --withdraw: no refusal of
    the request, DESIGN 1373 round 1), 2 refused or anything else."""
    return {'ok': 0, 'failed': 1, 'withdrawn': 4}.get(result.get('outcome'), 2)


def wait_for(queue, rid, cap):
    path = os.path.join(queue, 'results', rid + '.json')
    end = time.monotonic() + cap
    while time.monotonic() < end:
        if os.path.exists(path):
            with open(path) as f:
                result = json.load(f)
            print(summary(result))
            return outcome_status(result)
        time.sleep(1.0)
    where = 'in flight' if os.path.exists(os.path.join(queue, 'active', rid + '.json')) else \
        'served in pieces (--status names the one in flight)' if os.path.exists(
            os.path.join(queue, 'split', rid + '.json')) else 'queued'
    print('build_request: no answer within %d s; request %s is %s. Wait again: '
          'python3 -I tools/build_request.py --queue %s --wait-id %s' % (cap, rid, where, queue, rid))
    return 3


def status(queue):
    d = build_seat.queue_dirs(queue)
    lock = os.path.join(queue, 'runner.lock')
    if os.path.exists(lock):
        with open(lock) as f:
            print('runner: pid %s' % f.read().strip())
    else:
        print('runner: never started')
    held = read_held(queue)
    owner = held.get('build_path_owner')
    print('build path %s: %s' % (held.get('build_path'), 'holds %s (request %s)' % (owner.get('home'), owner.get(
        'request')) if owner else 'empty'))
    base = held.get('base')
    if base:
        print('base: tip %s; %s' % ((base.get('tip') or '')[:12], ', '.join(
            base_configuration(p, s) for p, s in sorted(base.get('presets', {}).items())) or 'no configuration built'))
    for st in held.get('directories', []):
        print('directory %s/%s/%s: tip %s, %s (--list for the sizes)' % (
            st.get('package'), st.get('preset'), st.get('kind'), (st.get('tip') or '')[:12], holder(st)))
    for n in names(d['split']):
        if n.endswith('.json') and not n.startswith('.'):
            try:
                with open(os.path.join(d['split'], n)) as f:
                    r = json.load(f)
                cur = r['current']['piece']
                print('split    %s  branch %s  %s in pieces: %s, %d of %d (request %s)' % (
                    n[:-5], r['request'].get('branch'), build_seat.ALL_TARGET, cur['configuration'], cur['index'] + 1,
                    cur['count'], r['current']['id']))
            except (OSError, ValueError, KeyError, TypeError):
                print('split    %s' % n[:-5])
    for kind in ('active', 'incoming'):
        for n in names(d[kind]):
            if n.endswith('.json') and not n.startswith('.'):
                try:
                    with open(os.path.join(d[kind], n)) as f:
                        r = json.load(f)
                except (OSError, ValueError):
                    r = {}
                print('%-8s %s  branch %s  %s files%s%s' % (
                    kind, n[:-5], r.get('branch'), len(r.get('files') or []),
                    '  a reviewer\'s probe' if r.get('review_probe') else '', '  remake' if r.get('remake') else '')
                    + ('  priority' if r.get('priority') else ''))
    return 0


def base_configuration(preset, s):
    """A configuration of the base in words: the tip it was last built at whole, and its last follow when that one
    failed, was stopped or was given up for a request (it is tried again)."""
    built = build_seat.Runner.built_at(s)
    text = '%s built at %s' % (preset, built[:12] if built else 'nothing')
    last = s.get('last_follow')
    if last:
        text += ' (its last follow, at %s: %s)' % ((last.get('tip') or '')[:12], last.get('why'))
    return text


def read_held(queue):
    try:
        with open(os.path.join(queue, 'held.json')) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def holder(st):
    """What a directory's tree holds now, in words; for a tip directory, also the programs of side A it keeps."""
    if st.get('kind') == 'tip':
        files = st.get('side_files') or []
        kept = ', '.join('%s%s' % (k['program'], ' (with %d benchmark file(s))' % len(k['files']) if k.get('files')
                                   else '') for k in st.get('kept') or [])
        return '%s, %s' % ('the tip and %d benchmark file(s)' % len(files) if files else 'the tip alone',
                           'side A of %s kept' % kept if kept else 'nothing kept')
    if st.get('composition'):
        return 'its files over the tip (the tree %s), %d request(s)' % (st['composition'][:12], st.get('requests', 0))
    return 'the tip alone, no request yet'


def listing(queue):
    """What the seat holds (DESIGN 1343): the base and every directory with the sizes `du` counts (a clone counts
    whole: the blocks it shares with the base are counted again) and what each holds; per package its hand-over
    directories."""
    held = read_held(queue)
    if not held:
        print('build_request: %s holds no held.json: no runner of this form has served it' % queue)
        return 0
    if 'directories' not in held:
        print('build_request: %s holds the held.json of a former form (DESIGN 1322 or 1335): a runner of this form '
              'has not served it yet' % queue)
        return 0
    owners = {}
    hroot = os.path.join(queue, 'handover')
    for rid in sorted(os.listdir(hroot)) if os.path.isdir(hroot) else []:
        try:
            with open(os.path.join(hroot, rid, 'handover.json')) as f:
                owners.setdefault(json.load(f).get('branch'), []).append(os.path.join(hroot, rid))
        except (OSError, ValueError, AttributeError):
            continue
    print('what the seat holds under %s (KB as du counts them; a clone counts whole); copies made by %s; %s GB free, '
          'no directory made below %s GB:' % (held.get('builds'), held.get('copy_mode'), held.get('free_gb'),
                                             held.get('min_free_gb')))
    base = held.get('base')
    if base:
        print('%-48s %10d KB  tip %s; %s' % ('the base', build_seat.du_kb(base['dir']), (base.get('tip') or '')[:12],
                                            ', '.join(base_configuration(p, s)
                                                      for p, s in sorted(base.get('presets', {}).items()))))
    for st in held.get('directories', []):
        last = st.get('last_request')
        print('%-48s %10d KB  tip %s; %s; last %s' % (
            '%s/%s/%s' % (st.get('package'), st.get('preset'), st.get('kind')), build_seat.du_kb(st['dir']),
            (st.get('tip') or '')[:12], holder(st),
            time.strftime('%Y-%m-%d %H:%M', time.localtime(last)) if last else 'never'))
    for branch, dirs in sorted(owners.items(), key=lambda kv: str(kv[0])):
        print('%-48s %10d KB  %d hand-over director%s' % (
            branch, sum(build_seat.du_kb(d) for d in dirs), len(dirs), 'y' if len(dirs) == 1 else 'ies'))
    print('hand-overs %d KB in %s' % (build_seat.du_kb(hroot), hroot))
    return 0


GATE_CHECKS = ('rules_lint', 'coro_stack_spill', 'include_cleaner')
# the runs that build a composition other than the package's (DESIGN 1327: --checks takes none of them)
OTHER_COMPOSITIONS = {'old_code': 'the old code: the tip with the test files alone, or with an older revision\'s',
                      'measure': 'side A: the tip alone',
                      'compile_time': 'the tip alone, beside the composition'}
HANDED_COMPOSITIONS = {'A': 'measure', 'old': 'old_code'}   # the hand-over's names of those compositions


def raw_diff(repo, a, b, env=None):
    """{path: (mode, blob) or None} of what tree b changes against tree a, submodule pointers included."""
    out = git(repo, 'diff-tree', '-r', '-z', '--no-renames', '--no-abbrev', a, b, env=env).split('\0')
    found = {}
    for i in range(0, len(out) - 1, 2):
        head, path = out[i], out[i + 1]
        if not head.startswith(':'):
            break
        _, new_mode, _, new, status = head[1:].split(' ')[:5]
        found[path] = None if status == 'D' else (new_mode, new)
    return found


def verify(queue, repo, answer, rev, at_tip, tip_ref, checks=False):
    """Whether an answer built exactly the commit rev on the answer's tip: the tree the answer laid
    (composition.tree) must be the tree git merge-tree makes of the answer's tip and rev, submodule pointers included
    (DESIGN 1322 round 1: one equality, right also for a file the package and the tip changed alike). With checks, the
    answer must also be the gate's: outcome ok, no old-code answer, and the steps of the three
    checks present and ok. 0 it is, 1 it is not, 2 an answer or commit that does not read. What it trusts: the answer
    file as written (the queue's directories are every agent's to write)."""
    # an id names a file of the queue's results; ANSWER is read as a file only when it says so (a path separator or
    # .json), never because a file of that name lies in the working directory
    path = answer if (os.sep in answer or answer.endswith('.json')) else os.path.join(queue or '', 'results',
                                                                                         answer + '.json')
    try:
        with open(path) as f:
            result = json.load(f)
        comp = result['composition']
        tip, files, laid = comp['tip'], comp['files'], comp['tree']
        commit = full_commit(repo, rev)
        # the trees the seat composed lie in its store (comp['objects']), never in the repository: git reads them there
        store = {'GIT_ALTERNATE_OBJECT_DIRECTORIES': comp['objects']} if comp.get('objects') else {}
        genv = dict(os.environ, **store)
        git(repo, 'cat-file', '-e', tip + '^{commit}')
        git(repo, 'cat-file', '-e', laid + '^{tree}', env=genv)
    except (OSError, ValueError, KeyError, TypeError) as e:
        print('build_request: --verify: %s is no answer of a build (%s: %s)' % (path, type(e).__name__, e),
              file=sys.stderr)
        return 2
    except Fail as e:
        print('build_request: --verify: %s' % e, file=sys.stderr)
        return 2
    r = subprocess.run(['git', '-C', repo, 'merge-tree', '--write-tree', '--name-only', '--no-messages', tip, commit],
                       capture_output=True, text=True, env=build_seat.git_env(genv))
    if r.returncode not in (0, 1):
        print('build_request: --verify: git merge-tree: %s' % r.stderr.strip()[:300], file=sys.stderr)
        return 2
    out = r.stdout.split('\n')
    print('answer %s (%s, branch %s): tip %s, tree %s, %d file(s); %s %s' % (
        result.get('id'), result.get('outcome'), result.get('branch'), tip[:12], laid[:12], len(files), rev,
        commit[:12]))
    if r.returncode == 1:
        print('  NOT the same: %s does not merge onto the answer\'s tip without a conflict, in %s' % (
            commit[:12], ', '.join(p for p in out[1:] if p)))
        return 1
    merged = out[0].strip()
    bad = []
    if merged != laid:
        # named file by file: what the answer laid against the merge, from the tip
        want, got = raw_diff(repo, tip, merged, genv), raw_diff(repo, tip, laid, genv)
        show = lambda e: 'removed' if e is None else '%s %s' % e
        for p in sorted(set(want) | set(got)):
            if p not in got:
                bad.append('missing: %s (the commit %s)' % (p, show(want[p])))
            elif p not in want:
                bad.append('too many: %s (the answer laid %s)' % (p, show(got[p])))
            elif got[p] != want[p]:
                bad.append('differs: %s (the answer %s, the commit %s)' % (p, show(got[p]), show(want[p])))
        if not bad:
            bad.append('the answer\'s tree %s is not the merge\'s %s' % (laid[:12], merged[:12]))
    now = full_commit(repo, tip_ref)
    if at_tip and now != tip:
        bad.append('the answer\'s tip %s is not the tip %s of %s now' % (tip[:12], now[:12], tip_ref))
    if result.get('review_probe') or result.get('scratch') or comp.get('review_probe'):
        bad.append('a reviewer\'s probe (files from outside the package\'s worktree): never the package\'s answer')
    if checks:
        if result.get('outcome') != 'ok':
            bad.append('the answer\'s outcome is %s, not ok' % result.get('outcome'))
        # each of these builds another composition beside the package's in the same request (the tip alone, or the
        # tip with older files): an answer holding one is not the gate's, whatever its order of runs
        others = {s.get('kind') for s in result.get('steps', []) if s.get('kind') in OTHER_COMPOSITIONS}
        # a measurement handed over without cases has no step of its own: its side A is a composition of the hand-over
        handed = (result.get('handover') or {}).get('compositions') or {}
        others |= {HANDED_COMPOSITIONS.get(name, 'old_code') for name in handed if name != 'package'}
        others = sorted(others)
        if others:
            bad.append('an answer with %s: it built another composition beside the package\'s (%s)' % (
                ', '.join(others), '; '.join(OTHER_COMPOSITIONS[k] for k in others)))
        for name in GATE_CHECKS:
            got = [s for s in result.get('steps', []) if s.get('kind') == 'check' and s.get('check') == name]
            if not got:
                bad.append('no step check %s' % name)
            elif not all(s.get('ok') for s in got):
                bad.append('the step check %s is not ok' % name)
    for b in bad:
        print('  ' + b)
    if bad:
        print('  NOT the same: %d difference(s)' % len(bad))
        return 1
    print('  the same: the answer\'s tree is %s merged onto the answer\'s tip, %d file(s) laid%s%s' % (
        commit[:12], len(files), '; the three checks ok' if checks else '',
        '' if now == tip else '; the tip of %s has moved since, to %s' % (tip_ref, now[:12])))
    return 0


def checkout_of(path):
    r = subprocess.run(['git', '-C', path, 'rev-parse', '--show-toplevel'], capture_output=True, text=True,
                       env=build_seat.git_env())
    return r.stdout.strip() if r.returncode == 0 else None


def main(argv):
    import argparse
    for flag, why in GONE.items():
        if flag in argv:
            print('build_request: %s is gone: %s' % (flag, why), file=sys.stderr)
            return 2
    ap = argparse.ArgumentParser(description='Ask the build seat to build and run (DESIGN 1303, 1322, 1343).')
    ap.add_argument('--queue', default=os.environ.get('SGCL_BUILD_SEAT_QUEUE'))
    ap.add_argument('--branch')
    ap.add_argument('--repo', help='the checkout whose files and repository the request reads (the working '
                                   'directory\'s, else this tool\'s)')
    ap.add_argument('--tip-ref', default='conservative-stack', help='the tip the package\'s base is taken against')
    ap.add_argument('--revision', metavar='REV', help='the set of a committed revision, not of the worktree')
    ap.add_argument('--file', action='append', default=[], metavar='PATH=FILE', help='FILE laid at PATH over the set')
    ap.add_argument('--drop', action='store_true', help='remove the package\'s directories and hand-overs')
    ap.add_argument('--remake', action='store_true', help='the coordinator\'s: the package\'s directory of the '
                    'preset made again from the base at the tip before the build (after a merge into the package)')
    ap.add_argument('--priority', action='store_true', help='the coordinator\'s: served before every request that '
                    'waits without it (a build or a drop; the merge gate\'s)')
    ap.add_argument('--hold', action='store_true', help='the coordinator\'s: hold the queue until --release or --cap')
    ap.add_argument('--release', metavar='ID', help='release the hold ID')
    ap.add_argument('--preset')
    ap.add_argument('-j', '--jobs', type=int)
    ap.add_argument('--target', action='append', default=[])
    ap.add_argument('--test', action='append', default=[], metavar='PROGRAM[:FILTER]')
    ap.add_argument('--hand', action='append', default=[], metavar='PROGRAM', help='build and hand over a copy')
    ap.add_argument('--fuzz', action='append', default=[], metavar='HARNESS', help='build and hand over a harness')
    ap.add_argument('--pages', action='append', default=[], metavar='PAGE')
    ap.add_argument('--probe', action='append', default=[], metavar='FILE.cpp')
    ap.add_argument('--old-code', metavar='PROGRAM[:FILTER]')
    ap.add_argument('--old-file', action='append', default=[])
    ap.add_argument('--old-revision', metavar='REV', help='the old code is the tip with the files of REV (a fix '
                                                          'round\'s previous commit)')
    ap.add_argument('--old-code-run', action='store_true', help='the seat also runs old_PROGRAM and gives a verdict')
    ap.add_argument('--measure', metavar='PROGRAM')
    ap.add_argument('--measure-file', action='append', default=[], metavar='PATH',
                    help='a benchmark source of the set (under benchmarks/) laid over side A too')
    ap.add_argument('--case', action='append', default=[], metavar='NAME=ARGS')
    ap.add_argument('--field', action='append', default=[])
    ap.add_argument('--runs', type=int, default=2)
    ap.add_argument('--check', action='append', default=[], choices=sorted(build_seat.CHECKS),
                    help='a check run in the package\'s directory: one of the merge gate\'s three, or an author\'s '
                    'check that starts a compiler over the headers')
    ap.add_argument('--compile-time', action='append', default=[], metavar='HEADER|UNIT',
                    help='the COMPILE: figures of a header or a unit, the tip alone against the package\'s files')
    ap.add_argument('--ctest', action='append', default=[], metavar='NAME', help='a ctest entry built and run')
    ap.add_argument('--cap', type=int, help='the time cap of every run, seconds')
    ap.add_argument('--json', help='a request file whose runs (and fields) are added')
    ap.add_argument('--wait', type=int, default=900)
    ap.add_argument('--no-wait', action='store_true')
    ap.add_argument('--wait-id')
    ap.add_argument('--withdraw', metavar='ID', help='remove a request of this package still waiting in the queue')
    ap.add_argument('--status', action='store_true')
    ap.add_argument('--list', action='store_true', help='what the seat holds, with sizes')
    ap.add_argument('--verify', nargs=2, metavar=('ANSWER', 'COMMIT'),
                    help='whether the answer built exactly COMMIT on its tip (status 0) or not (1)')
    ap.add_argument('--at-tip', action='store_true', help='with --verify: the answer\'s tip must be the tip now')
    ap.add_argument('--checks', action='store_true', help='with --verify: the answer must also be ok, of the package '
                                                         '(no old code), with the three checks ok')
    a = ap.parse_args(argv)
    repo = a.repo or checkout_of(os.getcwd()) or checkout_of(os.path.dirname(os.path.abspath(__file__)))
    if a.verify:
        if not repo:
            print('build_request: --verify needs a checkout of the repository (--repo)', file=sys.stderr)
            return 2
        return verify(os.path.abspath(a.queue) if a.queue else None, repo, a.verify[0], a.verify[1], a.at_tip,
                      a.tip_ref, a.checks)
    if not a.queue:
        print('build_request: no queue (--queue or $SGCL_BUILD_SEAT_QUEUE)', file=sys.stderr)
        return 2
    queue = os.path.abspath(a.queue)
    if not os.path.isdir(os.path.join(queue, 'incoming')):
        print('build_request: %s is not a seat queue (no incoming/)' % queue, file=sys.stderr)
        return 2
    if a.status:
        return status(queue)
    if a.list:
        return listing(queue)
    if a.wait_id:
        return wait_for(queue, a.wait_id, a.wait)
    if a.withdraw:
        return withdraw(queue, a, repo)
    if (a.hold or a.release or a.remake or a.priority) and os.environ.get(COORDINATOR_ENV) != '1':
        print('build_request: --hold, --release, --remake and --priority are the coordinator\'s (they stop and start '
              'every package\'s builds, make a package\'s directory again, or go before every package\'s request); '
              'set %s=1 to give one (a guard against a mistake, not against intent)' % COORDINATOR_ENV,
              file=sys.stderr)
        return 2
    if a.priority and (a.hold or a.release):
        print('build_request: --priority belongs to a build or a drop', file=sys.stderr)
        return 2
    if a.remake and (a.drop or a.hold or a.revision or a.file):
        print('build_request: --remake belongs to a build of the package\'s own files (not with --drop, --hold, '
              '--revision or --file)', file=sys.stderr)
        return 2
    if a.release:
        os.makedirs(os.path.join(queue, 'release'), exist_ok=True)
        with open(os.path.join(queue, 'release', a.release), 'w') as f:
            f.write('%f\n' % time.time())
        print('build_request: hold %s released' % a.release)
        return 0
    try:
        return ask(a, queue, repo)
    except Fail as e:
        print('build_request: %s' % e, file=sys.stderr)
        return 2


def ask(a, queue, repo):
    base_req = {}
    if a.json:
        with open(a.json) as f:
            base_req = json.load(f)
        if not isinstance(base_req, dict):
            raise Fail('--json %s: a request file is a JSON object' % a.json)
        # the former form's fields are refused as its options are, never dropped without a word (round 1, L2)
        former = [k for k in ('commit', 'alone') if k in base_req]
        if base_req.get('action') == 'withdraw':
            former.append('action "withdraw"')
        if former:
            raise Fail('--json %s holds %s of the former form: %s' % (a.json, ', '.join(former),
                                                                       '; '.join(FORMER_FIELDS[k] for k in former)))
        if 'piece' in base_req:
            raise Fail('--json %s holds "piece", the seat\'s own field of a request for all split into its '
                       'configurations (DESIGN 1525): ask --target all, and the seat splits it' % a.json)
        # the coordinator's fields pass the guard of their options, never around it (round 1, D6)
        theirs = [k for k in ('remake', 'priority') if base_req.get(k)]
        if base_req.get('action') == 'hold':
            theirs.append('action "hold"')
        if theirs and os.environ.get(COORDINATOR_ENV) != '1':
            raise Fail('--json %s holds %s, the coordinator\'s (as --remake, --priority and --hold): set %s=1 to '
                       'give it'
                       % (a.json, ' and '.join(theirs), COORDINATOR_ENV))
    if not repo:
        raise Fail('the working directory is no checkout of the repository (--repo CHECKOUT)')
    branch = a.branch or base_req.get('branch')
    if a.revision and not branch:
        r = subprocess.run(['git', '-C', repo, 'rev-parse', '--verify', '-q', 'refs/heads/' + a.revision],
                           capture_output=True, text=True, env=build_seat.git_env())
        branch = a.revision if r.returncode == 0 else None
    if not branch and not a.revision:
        branch = git(repo, 'rev-parse', '--abbrev-ref', 'HEAD').strip()
    if not branch or branch == 'HEAD':
        raise Fail('no branch names the package (a detached HEAD, or --revision of no branch): --branch B')
    if a.hold or a.drop:
        req = {'version': build_seat.VERSION, 'action': 'hold' if a.hold else 'drop', 'branch': branch,
               'submitted': time.time()}
        if a.hold:
            if not a.cap:
                raise Fail('--hold needs --cap SECONDS')
            req['cap'] = a.cap
        if a.priority:
            req['priority'] = True
        return submit(queue, make_id(branch), req, a, None)
    runs = list(base_req.get('runs', []))
    cap = {'cap': a.cap} if a.cap else {}
    for spec in a.test:
        prog, flt = split_spec(spec)
        runs.append(dict(kind='test', program=prog, **({'filter': flt} if flt else {}), **cap))
    for harness in a.fuzz:
        runs.append(dict(kind='fuzz', harness=harness, **cap))
    if a.pages:
        runs.append(dict(kind='pages', pages=a.pages, **cap))
    for p in a.probe:
        with open(p) as f:
            runs.append(dict(kind='probe', name=os.path.splitext(os.path.basename(p))[0], source=f.read(), **cap))
    if a.old_code:
        prog, flt = split_spec(a.old_code)
        runs.append(dict(kind='old_code', program=prog, **({'files': a.old_file} if a.old_file else {}),
                         **({'revision': full_commit(repo, a.old_revision)} if a.old_revision else {}),
                         **({'filter': flt} if flt else {}), **({'run': True} if a.old_code_run else {}), **cap))
    elif a.old_revision or a.old_file:
        raise Fail('--old-revision and --old-file belong to --old-code')
    if a.measure_file and not a.measure:
        raise Fail('--measure-file belongs to --measure: it names a benchmark source of the set laid over side A')
    for path in a.measure_file:
        why = build_seat.measure_file_problem(path)
        if why:
            raise Fail('--measure-file %s' % why)
    if a.measure:
        if bool(a.case) != bool(a.field):
            raise Fail('the seat runs the A/B cases with both --case NAME=ARGS and --field; with neither it hands the '
                       'two sides over')
        cases = []
        for c in a.case:
            name, _, args = c.partition('=')
            cases.append({'name': name, 'args': shlex.split(args)})
        runs.append(dict(kind='measure', program=a.measure, cases=cases, fields=a.field, runs=a.runs,
                         **({'files': a.measure_file} if a.measure_file else {}), **cap))
    for name in a.check:
        runs.append(dict(kind='check', check=name, **cap))
    if a.compile_time:
        runs.append(dict(kind='compile_time', sources=a.compile_time, **cap))
    for name in a.ctest:
        runs.append(dict(kind='ctest', name=name, **cap))
    preset = a.preset or base_req.get('preset')
    if not preset:
        raise Fail('no preset (--preset; the seat knows no preset by name)')
    rid = make_id(branch)
    objects = os.path.join(queue, 'payload', rid, 'objects')
    # the files --file lays go into the payload too: counted against SET_BYTES_MAX with the set, before any is written
    outside = {}
    for spec in a.file:
        path, sep, local = spec.partition('=')
        if not sep or not build_seat.tree_path_ok(path) or not os.path.isfile(local):
            raise Fail('--file %s: PATH=FILE, PATH inside the tree and FILE a file' % spec)
        outside['--file ' + path] = os.stat(local).st_size
    check_set_size(outside, 'the files of --file')
    if a.revision:
        commit = full_commit(repo, a.revision)
        base = git(repo, 'merge-base', commit, a.tip_ref).strip()
        files, committed, new = revision_set(repo, commit, base), None, set()
        source = {'revision': commit}
    elif branch == a.tip_ref:
        # the tip's own branch (a checkout of conservative-stack): the tip as committed, an empty set; nothing
        # of the checkout's uncommitted files goes with it (its untracked notes and caches are no package's files)
        top = checkout_of(repo)
        base = full_commit(top, 'HEAD')
        if base != full_commit(repo, a.tip_ref):
            raise Fail('the checkout %s is on %s but its HEAD is not %s: a request of the tip\'s branch builds the tip '
                       'as committed' % (top, branch, a.tip_ref))
        files, committed, new = {}, None, set()
        source = {'worktree': top, 'head': base, 'tip_alone': 'the tip as committed, no file of the checkout'}
    else:
        top = checkout_of(repo)
        merging = subprocess.run(['git', '-C', top, 'rev-parse', '-q', '--verify', 'MERGE_HEAD'], capture_output=True,
                                 text=True, env=build_seat.git_env()).stdout.strip()
        if merging:
            # the base is the merge base of HEAD with the tip, and HEAD is the commit before the merge until it is
            # committed: the merged files would be refused as changed on both sides (round 1, L1)
            raise Fail('a merge is in progress in %s (MERGE_HEAD %s), not committed: commit the merge, then ask again '
                       '(the set is taken against HEAD\'s merge base with %s, which only the committed merge moves)'
                       % (top, merging[:12], a.tip_ref))
        base = git(top, 'merge-base', 'HEAD', a.tip_ref).strip()
        files, committed, new = worktree_set(top, base, objects, outside)
        source = {'worktree': top, 'head': full_commit(top, 'HEAD')}
    env = dict(os.environ, GIT_OBJECT_DIRECTORY=objects)
    env.pop('GIT_ALTERNATE_OBJECT_DIRECTORIES', None)
    for spec in a.file:
        path, _, local = spec.partition('=')
        os.makedirs(objects, exist_ok=True)
        sha = git(repo, 'hash-object', '-w', '--path', path, os.path.abspath(local), env=env).strip()
        files[path] = {'path': path, 'mode': '100755' if os.stat(local).st_mode & 0o100 else '100644', 'blob': sha}
        if committed is not None:
            committed[path] = False
        source['files_from_outside'] = ' '.join(s.partition('=')[0] for s in a.file)
    strange = [p for p in a.measure_file if p not in files]
    if strange:
        shutil.rmtree(os.path.join(queue, 'payload', rid), ignore_errors=True)   # the blobs of a request not made
        raise Fail('--measure-file %s is no file of the set: side A takes the package\'s own benchmark sources, the '
                   'files it changed against its base (%s)' % (', '.join(strange), base[:12]))
    req = dict(base_req)
    for gone in ('commit', 'alone'):
        req.pop(gone, None)
    req.update(version=build_seat.VERSION, branch=branch, base=base, files=[files[p] for p in sorted(files)],
               source=source, preset=preset, jobs=a.jobs or base_req.get('jobs', 24),
               targets=a.target or base_req.get('targets', []), runs=runs, submitted=time.time())
    if a.hand:
        req['hand'] = a.hand
    if a.revision or a.file:
        req['review_probe'] = True   # files from outside the package's worktree: never the package's answer
    if a.remake:
        req['remake'] = True
    if a.priority:
        req['priority'] = True
    added = sum(1 for p, f in files.items() if not f.get('removed') and p in new)
    removed = sum(1 for f in files.values() if f.get('removed'))
    uncommitted = sorted(p for p, c in (committed or {}).items() if not c)
    about = '%s on base %s (%s): %d file(s), %d removed%s%s' % (
        branch, base[:12], a.tip_ref, len(files), removed,
        '' if committed is None else ', %d not committed%s' % (len(uncommitted), (': ' + ', '.join(
            uncommitted[:10]) + (' ...' if len(uncommitted) > 10 else '')) if uncommitted else ''),
        ', %d new and untracked' % added if added else '') + ('; the tip as committed alone' if 'tip_alone' in source
                                                             else '')
    return submit(queue, rid, req, a, about)


def withdraw(queue, a, repo):
    """--withdraw ID (DESIGN 1373): a request still waiting in incoming/ removed by the worktree (or --branch) of the
    package that made it, or by the coordinator (SGCL_BUILD_SEAT_COORDINATOR=1) whoever made it: moved to done/ by one
    rename, which the runner's own rename of it into active/ cannot both win, answered "withdrawn" with nothing done,
    its payload removed. One in flight or answered, or another package's, is refused with its state (status 2)."""
    rid = a.withdraw
    if not build_seat.NAME.fullmatch(rid) or rid.startswith('.'):
        print('build_request: --withdraw %r is no request id' % rid, file=sys.stderr)
        return 2
    d = build_seat.queue_dirs(queue)
    waiting = os.path.join(d['incoming'], rid + '.json')

    def state():
        try:
            with open(os.path.join(d['split'], rid + '.json')) as f:
                cur = json.load(f)['current']
            return 'served in pieces, one configuration at a time: withdraw its piece %s (%s), which cancels the ' \
                   'rest and answers it withdrawn' % (cur['id'], cur['piece']['configuration'])
        except (OSError, ValueError, KeyError, TypeError):
            pass
        if os.path.exists(os.path.join(d['active'], rid + '.json')):
            return 'in flight: the seat serves it now, and answers it as usual'
        try:
            with open(os.path.join(d['results'], rid + '.json')) as f:
                return 'answered (%s): nothing waits to be withdrawn' % json.load(f).get('outcome')
        except (OSError, ValueError, AttributeError):
            return 'no request %s waits in %s' % (rid, queue)
    try:
        with open(waiting) as f:
            req = json.load(f)
        if not isinstance(req, dict):
            req = {}
    except FileNotFoundError:
        print('build_request: --withdraw %s refused: %s' % (rid, state()), file=sys.stderr)
        return 2
    except (OSError, ValueError):
        req = {}
    coordinator = os.environ.get(COORDINATOR_ENV) == '1'
    who = 'the coordinator'
    if not coordinator:
        mine = a.branch
        if not mine and repo:
            try:
                mine = git(repo, 'rev-parse', '--abbrev-ref', 'HEAD').strip()
            except Fail:
                mine = None
        if not mine or mine != req.get('branch'):
            print('build_request: --withdraw %s refused: another package\'s request (%s; this is %s): only the '
                  'worktree that made it, or the coordinator (%s=1), withdraws it' % (rid, req.get('branch'), mine,
                                                                                    COORDINATOR_ENV), file=sys.stderr)
            return 2
        who = 'its package %s' % mine
    os.makedirs(d['done'], exist_ok=True)
    os.makedirs(d['results'], exist_ok=True)
    try:
        os.rename(waiting, os.path.join(d['done'], rid + '.json'))
    except FileNotFoundError:
        print('build_request: --withdraw %s refused: %s' % (rid, state()), file=sys.stderr)
        return 2
    # the rename comes first, so that the runner cannot also take the request; a piece of a split request found in
    # done/ without its answer is never queued again, and the seat answers it itself only once the file has stood
    # there build_seat.WITHDRAW_GRACE seconds by its time, which this sets to now (DESIGN 1525, round 1, D2)
    try:
        os.utime(os.path.join(d['done'], rid + '.json'))
    except OSError:
        pass
    now = time.time()
    build_seat.write_whole(os.path.join(d['results'], rid + '.json'), {
        'version': build_seat.VERSION, 'id': rid, 'action': req.get('action', 'build'), 'branch': req.get('branch'),
        'base': req.get('base'), 'preset': req.get('preset'), 'jobs': req.get('jobs'),
        'review_probe': bool(req.get('review_probe')), 'remake': bool(req.get('remake')),
        'priority': req.get('priority') is True, 'started': now, 'finished': now, 'steps': [], 'outcome': 'withdrawn',
        'withdrawn_by': who, 'reason': 'withdrawn by %s before it was served: nothing done' % who})
    shutil.rmtree(os.path.join(d['payload'], rid), ignore_errors=True)
    print('build_request: %s withdrawn by %s: nothing done' % (rid, who))
    return 0


def make_id(branch):
    return '%020d-%s-%d' % (time.time_ns(), build_seat.package_id_part(branch), os.getpid())


def submit(queue, rid, req, a, about):
    req['id'] = rid
    build_seat.write_whole(os.path.join(queue, 'incoming', rid + '.json'), req)
    ahead = [n for n in names(os.path.join(queue, 'incoming')) if n.endswith('.json')
             and not n.startswith('.') and n < rid + '.json']
    active = [n for n in names(os.path.join(queue, 'active')) if n.endswith('.json')]
    print('build_request: %s queued%s; %d ahead of it, %d in flight' % (rid, ': ' + about if about else '',
                                                                         len(ahead), len(active)))
    if a.no_wait:
        print(rid)
        return 0
    return wait_for(queue, rid, a.wait)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
