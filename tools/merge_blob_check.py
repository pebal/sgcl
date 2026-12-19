#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The merge gate's check of a branch's merges (DESIGN 948, 961): a file both sides changed that a merge took whole.

  python3 -I tools/merge_blob_check.py <repo> <base> <tip> [--entry FILE ...]

<repo> the git repository, <base> the branch's merge base with conservative-stack, <tip> the branch's tip. Every
merge commit in <base>..<tip> (a merge of conservative-stack into the branch, or any other) is read against the
merge base of its parents:

 1. TAKEN WHOLE (a refusal): a file that both parents changed since that base, the two changes different, whose
    blob in the merge is one parent's blob exactly, so the other parent's change is gone. This is how 6141a7357
    dropped DESIGN 881's harness change without a word (DESIGN 948 point 2). One such file passes: where git's own
    three-way merge of the file (`git merge-file -p <branch> <base> <merged side>`) is clean and gives exactly the
    blob the merge took, nothing of either side is lost (both sides made the same edit and one side more: the
    clean merge is the fuller side's blob). The result is compared byte for byte, so a change counts only at its
    place: a reverse apply of the gone side's diff would find its hunk at another place of the file that holds
    the same lines (two equal blocks, a generic context of `}` and blank lines) and pass a change that was dropped.
    A file deleted by either side, or binary, never passes so. A deliberate choice is let through
    when the merge commit's message, or the package's entry, names the file with its reason on a line

        WHOLE: <path>: <reason>

    (`- WHOLE:` as a list item too; the reason at least one word). The package's entry is what the branch adds
    to DESIGN.md between <base> and <tip> (the + lines of `git diff <base> <tip> -- DESIGN.md`), and every file
    given with --entry. A file deleted by one side and changed by the other counts the same way (the merge kept
    or dropped it whole).
 2. HUNKS (information, never failing): for every other file both parents changed, each parent's diff from the
    base is applied in reverse to the merge's version (`git apply -R --check`). Where that fails, the hunks are
    looked for without their context (the other side may have changed the lines around one: two entries added at
    one place of DESIGN.md): every run of a hunk's added lines in the result, a hunk that only removes lines with
    its removed run (and the context line before it) gone. A side neither finds may have lost a hunk: a pointer for
    the reader, not a verdict.

Output: a line `REFUSED: ...` for every file of point 1, `INFO: ...` for every side of point 2 that does not apply,
then a summary line `merge_blob_check: <n> merges, <m> files both sides changed, <r> taken whole, <i> hunk notes`.
Exit status 0 when nothing is refused, 1 when a file is (each named), 2 on a bad argument or a git failure.
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile

WHOLE = re.compile(r'^\s*(?:[-*]\s*)?WHOLE:\s*(\S+?)\s*:\s*(\S.*)$')


class GitError(Exception):
    pass


def git(repo, *args, check=True):
    r = subprocess.run(['git', '-C', repo] + list(args), capture_output=True)
    if check and r.returncode != 0:
        raise GitError('git %s: %s' % (' '.join(args), r.stderr.decode('utf-8', 'replace').strip()))
    return r


def text(repo, *args):
    return git(repo, *args).stdout.decode('utf-8', 'replace')


def blob(repo, commit, path):
    """The blob id of path in commit, or None when the commit has no such file."""
    r = git(repo, 'ls-tree', commit, '--', path, check=False)
    line = r.stdout.decode('utf-8', 'replace').strip()
    if r.returncode != 0 or not line:
        return None
    meta = line.split('\t', 1)[0].split()
    return meta[2] if len(meta) >= 3 and meta[1] == 'blob' else None


def changed(repo, a, b):
    out = git(repo, 'diff', '--no-renames', '--name-only', '-z', a, b).stdout.decode('utf-8', 'replace')
    return set(p for p in out.split('\0') if p)


def excused(lines):
    """The paths a WHOLE: line names with a reason."""
    names = set()
    for line in lines:
        m = WHOLE.match(line)
        if m and re.search(r'\w', m.group(2)):
            names.add(m.group(1))
    return names


def entry_lines(repo, base, tip, files):
    lines = []
    diff = text(repo, 'diff', '--no-renames', base, tip, '--', 'DESIGN.md')
    for line in diff.split('\n'):
        if line.startswith('+') and not line.startswith('+++'):
            lines.append(line[1:])
    for f in files:
        with open(f, encoding='utf-8', errors='replace') as fh:
            lines.extend(fh.read().split('\n'))
    return lines


def hunks_apply(repo, merge, base, side, path):
    """Whether the diff base..side of path applies in reverse to the merge's version (its hunks are there)."""
    patch = git(repo, 'diff', '--no-renames', '--binary', base, side, '--', path).stdout
    if not patch.strip():
        return True
    content = git(repo, 'show', '%s:%s' % (merge, path), check=False)
    if content.returncode != 0:
        return False
    with tempfile.TemporaryDirectory(prefix='merge_blob_check-') as d:
        target = os.path.join(d, path)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, 'wb') as fh:
            fh.write(content.stdout)
        pf = os.path.join(d, '.patch')
        with open(pf, 'wb') as fh:
            fh.write(patch)
        r = subprocess.run(['git', 'apply', '-R', '--check', pf], cwd=d, capture_output=True)
        if r.returncode == 0:
            return True
    return hunks_found(patch.decode('utf-8', 'replace'), content.stdout.decode('utf-8', 'replace'))


def file_bytes(repo, commit, path):
    """The bytes of path in commit, or None when the commit has no such file."""
    r = git(repo, 'show', '%s:%s' % (commit, path), check=False)
    return r.stdout if r.returncode == 0 else None


def merges_clean(repo, base, ours, theirs, merge, path):
    """Whether git's three-way merge of path (`git merge-file -p`, ours, base, theirs) is clean and gives exactly the
    merge's blob, byte for byte: then a file the merge took whole from one side lost nothing of the other. A file
    missing in any of the four commits (deleted by a side, or by the merge) or holding a NUL byte (binary) is no
    such file."""
    texts = [file_bytes(repo, c, path) for c in (ours, base, theirs, merge)]
    if any(t is None or b'\0' in t for t in texts):
        return False
    with tempfile.TemporaryDirectory(prefix='merge_blob_check-') as d:
        names = []
        for name, t in zip(('ours', 'base', 'theirs'), texts[:3]):
            f = os.path.join(d, name)
            with open(f, 'wb') as fh:
                fh.write(t)
            names.append(f)
        r = subprocess.run(['git', 'merge-file', '-p', '-q'] + names, capture_output=True)
        return r.returncode == 0 and r.stdout == texts[3]


def runs_of(lines, mark):
    """The runs of consecutive lines starting with mark in a hunk, without the mark."""
    runs, cur = [], []
    for l in lines:
        if l.startswith(mark):
            cur.append(l[1:])
        elif cur:
            runs.append(cur)
            cur = []
    if cur:
        runs.append(cur)
    return runs


def contains(lines, run):
    n = len(run)
    return any(lines[i:i + n] == run for i in range(len(lines) - n + 1))


def hunks_found(patch, result):
    """The check without context, where the reverse apply failed because the other side changed the lines around a
    hunk (two entries added at one place of DESIGN.md): every run of a hunk's added lines stands in the result, and a
    hunk that only removes lines has its removed run, with the context line before it, no more in the result."""
    lines = result.split('\n')
    hunks, cur = [], None
    for l in patch.split('\n'):
        if l.startswith('@@'):
            cur = []
            hunks.append(cur)
        elif cur is not None and l[:1] in ('+', '-', ' ') and not l.startswith(('+++', '---')):
            cur.append(l)
    for h in hunks:
        added = runs_of(h, '+')
        if added:
            if not all(contains(lines, run) for run in added):
                return False
            continue
        for i, l in enumerate(h):
            if l.startswith('-') and (i == 0 or not h[i - 1].startswith('-')):
                run = [x[1:] for x in h[i:] if x.startswith('-')]
                run = run[:next((k for k, x in enumerate(h[i:]) if not x.startswith('-')), len(run))]
                before = [h[i - 1][1:]] if i > 0 and h[i - 1].startswith(' ') else []
                if contains(lines, before + run):
                    return False
    return True


def short(repo, c):
    return text(repo, 'rev-parse', '--short=9', c).strip()


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('repo')
    ap.add_argument('base')
    ap.add_argument('tip')
    ap.add_argument('--entry', action='append', default=[], help='a file of the package\'s entry (WHOLE: lines)')
    a = ap.parse_args(argv)
    try:
        base = text(a.repo, 'rev-parse', '--verify', a.base + '^{commit}').strip()
        tip = text(a.repo, 'rev-parse', '--verify', a.tip + '^{commit}').strip()
        entry = excused(entry_lines(a.repo, base, tip, a.entry))
        merges = text(a.repo, 'rev-list', '--merges', '--reverse', '%s..%s' % (base, tip)).split()
        both_count = refused = notes = 0
        for m in merges:
            parents = text(a.repo, 'rev-list', '--parents', '-n', '1', m).split()[1:]
            message = excused(text(a.repo, 'log', '-1', '--format=%B', m).split('\n'))
            ok = message | entry
            for i in range(1, len(parents)):
                ours, theirs = parents[0], parents[i]
                mb = git(a.repo, 'merge-base', ours, theirs, check=False).stdout.decode().strip()
                if not mb:
                    continue
                both = sorted(changed(a.repo, mb, ours) & changed(a.repo, mb, theirs))
                for path in both:
                    bb, b1, b2, bm = (blob(a.repo, c, path) for c in (mb, ours, theirs, m))
                    if b1 == b2:
                        continue  # the same change on both sides
                    both_count += 1
                    whole = None
                    if bm == b1 and b2 != bb:
                        whole = ('the branch', ours, 'the merged side', theirs)
                    elif bm == b2 and b1 != bb:
                        whole = ('the merged side', theirs, 'the branch', ours)
                    if whole and merges_clean(a.repo, mb, ours, theirs, m, path):
                        continue  # git's clean three-way merge is the blob taken: nothing of either side lost
                    if whole:
                        if path in ok:
                            continue
                        refused += 1
                        print('REFUSED: merge %s took %s whole from %s (%s): the change of %s (%s) since %s is gone; '
                              'name it in the merge\'s message or the package\'s entry as "WHOLE: %s: <reason>"'
                              % (short(a.repo, m), path, whole[0], short(a.repo, whole[1]), whole[2],
                                 short(a.repo, whole[3]), short(a.repo, mb), path))
                        continue
                    for name, side in (('the branch', ours), ('the merged side', theirs)):
                        if blob(a.repo, side, path) == bb:
                            continue
                        if not hunks_apply(a.repo, m, mb, side, path):
                            notes += 1
                            print('INFO: merge %s, %s: a hunk of %s (%s) since %s does not apply in reverse to the '
                                  'result (git apply -R --check): read whether it was kept'
                                  % (short(a.repo, m), path, name, short(a.repo, side), short(a.repo, mb)))
        print('merge_blob_check: %d merges, %d files both sides changed, %d taken whole, %d hunk notes'
              % (len(merges), both_count, refused, notes))
        return 1 if refused else 0
    except GitError as e:
        print('merge_blob_check: %s' % e, file=sys.stderr)
        return 2
    except OSError as e:
        print('merge_blob_check: %s' % e, file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
