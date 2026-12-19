#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The test of tools/merge_blob_check.py (DESIGN 948, 961), over scratch git repositories made here.

Each case is a repository whose base holds a.txt and b.txt (twelve lines each); a branch `cs` (conservative-stack)
and a branch `pkg` (the package) change them, then `pkg` merges `cs`:

  1. a merge that takes the package's a.txt whole (`git merge -s ours`), dropping cs's change: exit 1, a.txt
     named with both sides; b.txt, changed by cs alone, no finding
  2. a merge that keeps both changes (a clean merge of different lines): exit 0, no refusal, no hunk note
  3. a merge that takes cs's a.txt whole after a conflict (`git checkout --theirs`): exit 1, the branch's change
     named as the one gone
  4. case 1 with `WHOLE: a.txt: <reason>` in the merge's message: exit 0; with `WHOLE: a.txt:` and no reason:
     exit 1; the line naming another file: exit 1
  5. case 1 with the WHOLE line added to DESIGN.md by the package (its entry): exit 0; the line in a file given
     with --entry: exit 0
  6. a merge whose result is neither parent but lost one hunk of cs's (an edit after a conflict): exit 0 with an
     INFO line naming the file and cs's side; both sides adding lines at one place, the merge keeping both: the
     reverse apply fails on the context, the hunks are found without it, no INFO
  7. both sides making the same change: nothing to say; both sides making the same edit and the package one more,
     the clean merge being the package's blob: cs's diff applies to it in reverse, nothing refused; the same with
     a second change of cs's that a `-s ours` merge drops: exit 1; a change of cs's whose hunk, context and all,
     also stands at another place of the package's blob (two equal blocks, cs adding a line to the second; cs
     deleting one of two equal blocks; a context of `}`, blank lines and `break;`), dropped by a `-s ours` merge:
     exit 1, git's three-way result differs from the blob taken
  8. a file cs deleted and the package changed, the merge keeping the package's version whole: exit 1
  9. a branch without merges: exit 0, "0 merges"; a base that is no commit: exit 2

Exit status 0 when every check passes.
"""

import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(os.path.dirname(os.path.dirname(HERE)), 'tools', 'merge_blob_check.py')
FAILS = []


def check(cond, what):
    print('%s %s' % ('ok  ' if cond else 'FAIL', what))
    if not cond:
        FAILS.append(what)


def git(repo, *args, ok=True):
    env = dict(os.environ, GIT_AUTHOR_NAME='t', GIT_AUTHOR_EMAIL='t@t', GIT_COMMITTER_NAME='t',
               GIT_COMMITTER_EMAIL='t@t', GIT_CONFIG_GLOBAL='/dev/null', GIT_CONFIG_SYSTEM='/dev/null')
    r = subprocess.run(['git', '-C', repo] + list(args), capture_output=True, text=True, env=env)
    if ok and r.returncode != 0:
        raise RuntimeError('git %s: %s' % (' '.join(args), r.stderr))
    return r


def lines(tag, change=None):
    out = ['%s line %d' % (tag, i) for i in range(1, 13)]
    for i, t in (change or {}).items():
        out[i] = t
    return '\n'.join(out) + '\n'


def write(repo, name, content):
    with open(os.path.join(repo, name), 'w') as f:
        f.write(content)


def commit(repo, msg, *names):
    git(repo, 'add', *names)
    git(repo, 'commit', '-q', '-m', msg)


def make(root, name, cs_a=None, pkg_a=None, cs_b=True, cs_delete_a=False):
    """A repository: base a.txt, b.txt, DESIGN.md; cs changes a.txt (cs_a) and b.txt, pkg changes a.txt (pkg_a)."""
    repo = os.path.join(root, name)
    os.makedirs(repo)
    git(repo, 'init', '-q', '-b', 'cs')
    write(repo, 'a.txt', lines('a'))
    write(repo, 'b.txt', lines('b'))
    write(repo, 'DESIGN.md', '# DESIGN\n')
    commit(repo, 'base', 'a.txt', 'b.txt', 'DESIGN.md')
    git(repo, 'branch', 'pkg')
    if cs_delete_a:
        git(repo, 'rm', '-q', 'a.txt')
        git(repo, 'commit', '-q', '-m', 'cs deletes a')
    elif cs_a is not None:
        write(repo, 'a.txt', lines('a', cs_a))
        commit(repo, 'cs changes a', 'a.txt')
    if cs_b:
        write(repo, 'b.txt', lines('b', {6: 'b changed by cs'}))
        commit(repo, 'cs changes b', 'b.txt')
    git(repo, 'checkout', '-q', 'pkg')
    if pkg_a is not None:
        write(repo, 'a.txt', lines('a', pkg_a))
        commit(repo, 'pkg changes a', 'a.txt')
    return repo


def make_file(root, name, base, cs, pkg):
    """A repository whose base holds f.txt = base; cs and pkg each commit their own f.txt."""
    repo = os.path.join(root, name)
    os.makedirs(repo)
    git(repo, 'init', '-q', '-b', 'cs')
    write(repo, 'f.txt', base)
    commit(repo, 'base', 'f.txt')
    git(repo, 'branch', 'pkg')
    write(repo, 'f.txt', cs)
    commit(repo, 'cs changes f', 'f.txt')
    git(repo, 'checkout', '-q', 'pkg')
    write(repo, 'f.txt', pkg)
    commit(repo, 'pkg changes f', 'f.txt')
    return repo


def offset_applies(repo):
    """Whether cs's diff of f.txt from the merge base applies in reverse to the merge's f.txt (`git apply -R --check`,
    which finds a hunk at any place): true in the cases of 7c, where cs's change was dropped all the same."""
    base = git(repo, 'merge-base', 'HEAD^1', 'HEAD^2').stdout.strip()
    diff = git(repo, 'diff', base, 'HEAD^2', '--', 'f.txt').stdout
    p = subprocess.run(['git', '-C', repo, 'apply', '-R', '--check'], input=diff, capture_output=True, text=True)
    return p.returncode == 0


def run(repo, *extra):
    base = git(repo, 'merge-base', 'cs', 'pkg').stdout.strip()
    r = subprocess.run([sys.executable, '-I', TOOL, repo, base, 'pkg'] + list(extra), capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def main():
    with tempfile.TemporaryDirectory(prefix='merge_blob_check_test-') as root:
        # 1. the package's side taken whole
        r = make(root, 'ours', cs_a={0: 'a changed by cs'}, pkg_a={10: 'a changed by pkg'})
        git(r, 'merge', '-q', '-s', 'ours', '--no-edit', 'cs')
        rc, out = run(r)
        check(rc == 1, '1: a merge taking a.txt whole from the branch is refused (rc %d)' % rc)
        check('REFUSED: merge' in out and 'a.txt whole from the branch' in out and 'the merged side' in out,
              '1: the refusal names a.txt and both sides')
        check('b.txt' not in out, '1: b.txt, changed by one side alone, gives nothing')
        check('1 merges, 1 files both sides changed, 1 taken whole' in out, '1: the summary counts it')

        # 2. both changes kept
        r = make(root, 'both', cs_a={0: 'a changed by cs'}, pkg_a={10: 'a changed by pkg'})
        git(r, 'merge', '-q', '--no-edit', 'cs')
        rc, out = run(r)
        check(rc == 0 and 'REFUSED' not in out and 'INFO' not in out, '2: a merge keeping both is clean (rc %d)' % rc)
        check('1 files both sides changed, 0 taken whole, 0 hunk notes' in out, '2: the summary')

        # 3. the merged side taken whole after a conflict
        r = make(root, 'theirs', cs_a={4: 'a changed by cs'}, pkg_a={4: 'a changed by pkg'})
        git(r, 'merge', '-q', '--no-edit', 'cs', ok=False)
        git(r, 'checkout', '--theirs', 'a.txt')
        git(r, 'add', 'a.txt')
        git(r, 'commit', '-q', '--no-edit')
        rc, out = run(r)
        check(rc == 1 and 'a.txt whole from the merged side' in out and 'the change of the branch' in out,
              '3: a merge taking cs\'s a.txt whole is refused, the branch\'s change named (rc %d)' % rc)

        # 4. the reason in the merge's message
        r = make(root, 'msg', cs_a={0: 'a changed by cs'}, pkg_a={10: 'a changed by pkg'})
        git(r, 'merge', '-q', '-s', 'ours', '-m', 'Merge cs\n\nWHOLE: a.txt: cs\'s line is superseded by ours', 'cs')
        rc, out = run(r)
        check(rc == 0 and 'REFUSED' not in out, '4: WHOLE: a.txt with a reason in the message lets it through')
        r = make(root, 'msg_noreason', cs_a={0: 'a changed by cs'}, pkg_a={10: 'a changed by pkg'})
        git(r, 'merge', '-q', '-s', 'ours', '-m', 'Merge cs\n\nWHOLE: a.txt:', 'cs')
        rc, out = run(r)
        check(rc == 1, '4: WHOLE: a.txt without a reason is refused (rc %d)' % rc)
        r = make(root, 'msg_other', cs_a={0: 'a changed by cs'}, pkg_a={10: 'a changed by pkg'})
        git(r, 'merge', '-q', '-s', 'ours', '-m', 'Merge cs\n\nWHOLE: b.txt: another file', 'cs')
        rc, out = run(r)
        check(rc == 1 and 'a.txt' in out, '4: a WHOLE line of another file is refused (rc %d)' % rc)

        # 5. the reason in the package's entry
        r = make(root, 'entry', cs_a={0: 'a changed by cs'}, pkg_a={10: 'a changed by pkg'})
        write(r, 'DESIGN.md', '# DESIGN\n\n## 999. A package\n\n- WHOLE: a.txt: the package rewrote the file\n')
        commit(r, 'DESIGN 999', 'DESIGN.md')
        git(r, 'merge', '-q', '-s', 'ours', '--no-edit', 'cs')
        rc, out = run(r)
        check(rc == 0 and 'REFUSED' not in out, '5: a WHOLE line the package adds to DESIGN.md lets it through')
        r = make(root, 'entry_file', cs_a={0: 'a changed by cs'}, pkg_a={10: 'a changed by pkg'})
        git(r, 'merge', '-q', '-s', 'ours', '--no-edit', 'cs')
        ef = os.path.join(root, 'entry.md')
        write(root, 'entry.md', 'WHOLE: a.txt: kept on purpose\n')
        rc, out = run(r, '--entry', ef)
        check(rc == 0, '5: a WHOLE line in a file given with --entry lets it through (rc %d)' % rc)

        # 6. a hunk lost in a merge that is neither parent
        r = make(root, 'hunk', cs_a={0: 'a changed by cs', 8: 'a also changed by cs'}, pkg_a={4: 'a changed by pkg'})
        git(r, 'merge', '-q', '--no-commit', 'cs', ok=False)
        write(r, 'a.txt', lines('a', {0: 'a changed by cs', 4: 'a changed by pkg'}))  # line 9's change lost
        git(r, 'add', 'a.txt')
        git(r, 'commit', '-q', '--no-edit')
        rc, out = run(r)
        check(rc == 0 and 'REFUSED' not in out, '6: a result that is neither parent is not refused (rc %d)' % rc)
        check('INFO: merge' in out and 'a.txt: a hunk of the merged side' in out and 'hunk of the branch' not in out,
              '6: the lost hunk of cs is an INFO line, the branch\'s side applies')

        # 6b. both sides adding lines at one place, the merge keeping both: the reverse apply fails on the context,
        #     the hunks are found without it, no INFO
        r = make(root, 'adjacent', cs_a={5: 'a line 6\ncs added'}, pkg_a={5: 'a line 6\npkg added'})
        git(r, 'merge', '-q', '--no-commit', 'cs', ok=False)
        write(r, 'a.txt', lines('a', {5: 'a line 6\ncs added\npkg added'}))
        git(r, 'add', 'a.txt')
        git(r, 'commit', '-q', '--no-edit')
        rc, out = run(r)
        check(rc == 0 and 'INFO' not in out, '6b: two additions at one place, both kept: no INFO (rc %d) %s' % (rc, out))

        # 7. the same change on both sides
        r = make(root, 'same', cs_a={2: 'the same change'}, pkg_a={2: 'the same change'})
        git(r, 'merge', '-q', '--no-edit', 'cs')
        rc, out = run(r)
        check(rc == 0 and '0 files both sides changed' in out, '7: the same change on both sides says nothing')

        # 7b. the same edit on both sides, the package one more: the clean merge is the package's blob, cs's
        #     change is in it (870f5be6f's oauth2.h)
        r = make(root, 'same_more', cs_a={1: 'the same edit'}, pkg_a={1: 'the same edit', 9: 'a changed by pkg'})
        git(r, 'merge', '-q', '--no-edit', 'cs')
        mb = git(r, 'rev-parse', 'HEAD:a.txt').stdout.strip()
        pb = git(r, 'rev-parse', 'HEAD^1:a.txt').stdout.strip()
        check(mb == pb, '7b: the clean merge is the package\'s blob of a.txt')
        rc, out = run(r)
        check(rc == 0 and 'REFUSED' not in out and 'INFO' not in out,
              '7b: the same edit and one more on the package\'s side is not refused (rc %d) %s' % (rc, out))
        r = make(root, 'same_more_lost', cs_a={1: 'the same edit', 5: 'a changed by cs'},
                 pkg_a={1: 'the same edit', 9: 'a changed by pkg'})
        git(r, 'merge', '-q', '-s', 'ours', '--no-edit', 'cs')
        rc, out = run(r)
        check(rc == 1 and 'a.txt whole from the branch' in out,
              '7b: the same with a change of cs\'s dropped is refused (rc %d)' % rc)

        # 7c. cs's change and its context stand at another place of the package's blob too: a reverse apply
        #     finds the hunk there (an offset), the three-way merge puts it at its place
        block = ['p', 'q', 'r', 's', 't', 'u']
        blocks = lambda *bs: '\n'.join(sum(bs, [])) + '\n'
        with_x = ['p', 'q', 'r', 'X', 's', 't', 'u']
        tail = ['v', 'w', 'x', 'y', 'z']
        r = make_file(root, 'equal_blocks', blocks(with_x, block, tail), blocks(with_x, with_x, tail),
                      blocks(with_x, block, tail[:-1] + ['z changed by pkg']))
        git(r, 'merge', '-q', '-s', 'ours', '--no-edit', 'cs')
        rc, out = run(r)
        check(rc == 1 and 'f.txt whole from the branch' in out,
              '7c: cs\'s X added to the second of two equal blocks, dropped: refused (rc %d)' % rc)
        check(offset_applies(r), '7c: (the case is the hole: cs\'s diff applies in reverse at another place)')
        r = make_file(root, 'equal_blocks_del', blocks(block, block, tail), blocks(block, tail),
                      blocks(block, block, tail[:-1] + ['z changed by pkg']))
        git(r, 'merge', '-q', '-s', 'ours', '--no-edit', 'cs')
        rc, out = run(r)
        check(rc == 1 and 'f.txt whole from the branch' in out,
              '7c: cs\'s deletion of one of two equal blocks, dropped: refused (rc %d)' % rc)
        check(offset_applies(r), '7c: (the case is the hole: cs\'s diff applies in reverse at another place)')
        case = lambda n, body: ['case %d:' % n, '    {'] + ['        %s();' % c for c in body] + \
            ['        break;', '    }', '']
        base = blocks(case(1, ['a', 'b', 'c']), case(2, ['a', 'b']), case(3, ['a', 'b']), ['end 1', 'end 2', 'end 3', 'end 4'])
        r = make_file(root, 'generic_context', base,
                      base.replace('case 3:\n    {\n        a();\n        b();\n',
                                   'case 3:\n    {\n        a();\n        b();\n        c();\n'),
                      base.replace('end 4', 'end 4 changed by pkg'))
        git(r, 'merge', '-q', '-s', 'ours', '--no-edit', 'cs')
        rc, out = run(r)
        check(rc == 1 and 'f.txt whole from the branch' in out,
              '7c: cs\'s line after a generic context (b(); break; }) dropped: refused (rc %d)' % rc)
        check(offset_applies(r), '7c: (the case is the hole: cs\'s diff applies in reverse at another place)')

        # 8. a file deleted by cs, kept whole by the package
        r = make(root, 'deleted', cs_delete_a=True, pkg_a={3: 'a changed by pkg'})
        git(r, 'merge', '-q', '-s', 'ours', '--no-edit', 'cs')
        rc, out = run(r)
        check(rc == 1 and 'a.txt whole from the branch' in out, '8: a deletion dropped whole is refused (rc %d)' % rc)

        # 9. no merges, a bad base
        r = make(root, 'none', cs_a=None, pkg_a={3: 'a changed by pkg'})
        rc, out = run(r)
        check(rc == 0 and '0 merges' in out, '9: a branch without merges is clean')
        p = subprocess.run([sys.executable, '-I', TOOL, r, 'no-such-commit', 'pkg'], capture_output=True, text=True)
        check(p.returncode == 2, '9: a base that is no commit exits 2 (rc %d)' % p.returncode)

    print('merge_blob_check_test: %d failed' % len(FAILS))
    return 1 if FAILS else 0


if __name__ == '__main__':
    sys.exit(main())
