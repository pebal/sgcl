# The lint of the public text

`tools/lint_public_text.py` reads the files of the tree that go public and reports three kinds of private text: a path
that names an account of a machine or a directory of the agents' harness (Y1), a reference to an issue or a pull
request of another project (Y2), and the name of the account running the tool as a word of its own (Y3; DESIGN
1193, 1225). The public repository receives every tracked file but `DESIGN.md` at the root,
which stays private and is exempt by its path (DESIGN 862, 1165, 1182). With `--message` the tool checks a text that
is no file of the tree: the description of a public commit.

The tool reads the files `git ls-files` lists, as they stand in the work tree: sources, tests, test data, tools,
scripts, CMake files, pages, `NOTICE`, the files at the root, and the binary files: object files, fuzz seeds,
images. A symbolic link is read as the path it points to, the text git stores for it; a submodule is no file.
Untracked files are never read. `DESIGN.md` at the root is the one exempt path: a `DESIGN.md` anywhere else is read.
A text is read as it is written, in any language: a comment, a string and a page's prose are read like code, and
nothing is blanked. A file whose first 8 KB hold a NUL byte is binary, and its bytes are read for every code too
(DESIGN 1182): each run of printable ASCII bytes and tabs that holds a word of the search is read as a line, from at
most 4096 bytes before the word. Y1 and Y2 read the runs their own words start (and a `#` before a digit); Y3 reads
runs of its own, which the account's name alone starts, so what Y1 and Y2 report, and the digest of a baseline row,
are the same under every account and with Y3 off.

Unlike [lint_rules_grep](lint_rules_grep.md), which walks chosen directories for C++ sources and pages, blanks
comments and literals and reads a mark only after `//`, this tool reads every tracked file in any syntax; it keeps
lint_rules_grep's conventions: codes, information codes first, a baseline, a mark with its reason on the line.

## What it checks

| Code | What it reports | What it leaves |
|---|---|---|
| Y1 | A private path. A home directory with the account's name spelled out at the start of an absolute path: `/Users/<name>`, `/home/<name>`, a drive's Users directory (`C:\Users\<name>`, `C:/Users/<name>`, with any number of slashes or backslashes, as an escaped string spells them; the drive's form read in any case); the path starts where no word character, `.`, `/`, `-`, `~`, `$` or `%` stands before its first slash, so after the start of a line, a space, a quote, a `=` or a scheme's `:` (`file:///Users/<name>`), or right after a one-letter option at the start of a word (`-I/Users/<name>`, `-L/home/<name>`; a drive's form also after `/I`, as MSVC spells it). A directory of the agents' harness: a directory under `/tmp` or `/private/tmp` whose name starts with `claude-`, with what lies under it, and a path under `.claude/projects` | `~/…`, `$HOME/…`, `%USERPROFILE%`; a name the tree uses as an example, compared in lower case: `me`, `you`, `user`, `username`, `someone`, `alice`, `bob`, `ann`, `ada`, `sgcl`, `sgcl-test-home`, `fuzz`, `u`, `f`, `x`, `up` and `v` (the SFTP server's binary fuzz seeds), `nodejs` (the TOML specification's example), `city` and `zip` (the keys of a JSON pointer under a field named `home`); a directory of the system under a home's root (`Shared`, `Public`, `Default`, `Guest`, `All`); a name of dots alone; a system path without an account (`/usr/…`, `/opt/homebrew/…`, `/private/tmp` alone); a home's root alone; a home inside a longer path or an address (`example.com/home/x`, `a/home/x`: a URL's path or a JSON pointer, no file of a machine) |
| Y2 | A reference to an issue or a pull request of another project: `OWNER/REPO#N`, the form a code host links, `N` a number from 1; an address of an issue, a pull or merge request or a discussion on `github.com`, `gitlab.com` or a host whose name starts with `gitlab.`, under any subdomain (an address of the hosts' API too), a GitLab group's subgroups and its `/-/` part read; the address read in any case | The issue named in words, `LLVM issue 236815`, the spelling the tree uses; a bare `#N` in a file (colours, preprocessor lines and the numbers of lists would drown it); `OWNER/REPO#N` after a word character, `.`, `/`, `@` or `-` (a path with more parts, an address's fragment); `OWNER/REPO#N` with a number starting with 0 |
| Y3 | The name of the account running the tool, as a word of its own, in any case of its ASCII letters (a letter outside ASCII that folds to one, U+017F the long s or U+212A the Kelvin sign, is no spelling of it): no letter, digit or `_` stands before or after it (`<name>-ci`, `x-<name>-y`), but in a binary file a digit may stand before it, as a tar header's version field does before its owner's name. The name is the one `--account NAME` gives, else the environment's `USER`, else `LOGNAME`, else the system's record of the user | The name as the account of a home directory (`/Users/<name>`, `/home/<name>`, a drive's form), which is Y1's; the name inside a longer word (`<name>s`, `<name>_x`); every name while Y3 is off: no name found, `--account ''`, and, as the default name (under `--account` a bad call), a name shorter than four characters, a placeholder's or a service account's name (the names of examples Y1 leaves, and `root`, `admin`, `runner`, `ubuntu`, `build`, `jenkins`, `travis`, `docker`, `nobody`, `test`, `dev`, `github` and the other system and build-service accounts the script lists), a name holding a character other than a letter, a digit, `.`, `_` or `-` |

With `--message FILE` Y1 and Y2 are read in the strict form a commit's description needs, where the code host links
more: Y2 reports also a bare `#N` (a number after a `#` that no word character, `&` or `#` precedes) and `GH-N` in
any case, both of which the code host links to an issue of the repository; Y1 is read as in a file; Y3 is not read.

Y1 and Y2 are gate codes (DESIGN 1182): a finding that no mark accepts and the baseline does not hold fails the
run. They entered as information codes (DESIGN 1050) and were promoted by the owner's decision, the tree's two
findings frozen in the baseline. Y3 has two kinds (DESIGN 1225), chosen by where its name comes from:

- Where `--account NAME` gives the name, Y3 is a gate code: its finding is an `error` line, counted as new, and
  fails the run. It is the form for the coordinator's merge gate and integration lints, which pass the account of
  the machine the project is made on (DESIGN 1225).
- Under the default name (`USER`, `LOGNAME`, the user record), as the ctest runs on anybody's machine, Y3 is an
  information code: its finding is an `info` line, counted, and leaves the exit status alone, so nobody's run is
  refused for a word that happens to be the name of his account.

In both kinds Y3 takes no mark and no row of the baseline: the account's name in a tracked file is taken out, not
accepted. `--account` with a name Y3 cannot read (shorter than four characters, a placeholder's or a service
account's, or holding another character) is a bad call: the run reads no file, prints
`lint_public_text: --account: Y3 cannot read this name (<the reason>): give another, or --account '' to turn Y3 off`
and ends with status 2, since a gate asked for and silently off would pass anything. `--account ''` turns Y3 off,
and so does such a name when it is the default one. While Y3 is off, the run prints
`lint_public_text: Y3 off: <the reason>` before its last line. Y3 found the account's name in three binary fuzz
seeds, as the owner of their tar entries, and none since `tools/fuzz_seed_owners.py` rewrote them.

In a text file a line gives at most one finding a code, the first on the line, and the findings come in the order of
the lines. Each is a line `<file>:<line>: <kind>: lint-public-text <code>: <what>`, the kind `error` for a new
finding, `baselined` for a frozen one, printed only with `--baselined`, and `info` for a code of information (Y3
under the default name); `<what>` names the spelling found, but Y3's names none, so the name is printed nowhere: it
reads `the name of the account running the tool, as a word of its own`. A binary file has no lines: its finding is
a line `<file>: <kind>: lint-public-text <code>: <what> (a binary file, at byte <N>, <K> times)`,
one a code and a spelling found, at its first offset, with the exact number of places where it stands in the file
(no count when it stands once): runs of printable bytes that several words of the search reach are joined before
they are read, so each place is counted once. The line names no other byte of the file. The last line counts the
files read and the binary files among them, the time, the findings by kind (`new`, `baselined`, `marked`,
`information`), the bad marks, the findings per code and per top directory of the tree, and Y3's kind in the run
(`Y3 gate`, `Y3 information` or `Y3 off`); a run over the tree on 2026-11-11, under a load average of 21, ended with:

```text
lint_public_text: 19460 files (3138 binary) in 2.17 s, 0 new, 2 baselined, 0 marked, 0 information, 0 bad marks; per code: Y1 1 Y2 1; per directory: Y1 tests/ 1 Y2 tools/ 1; Y3 information
```

`--list-codes` prints each code with its meaning, one line a code, Y3's line ending in
`(a gate code under --account NAME, else information)`.

## Running it

```sh
python3 -I tools/lint_public_text.py                          # every tracked file of the tree
python3 -I tools/lint_public_text.py docs/tools tests/net     # the tracked files under paths of the root
python3 -I tools/lint_public_text.py --baselined              # the frozen findings printed too
python3 -I tools/lint_public_text.py --root TREE              # another git work tree, from its top
python3 -I tools/lint_public_text.py --baseline FILE          # another baseline than the tree's
python3 -I tools/lint_public_text.py --update-baseline        # freeze today's findings (the whole tree)
python3 -I tools/lint_public_text.py --message FILE           # a commit's description, - for the standard input
python3 -I tools/lint_public_text.py --account NAME           # Y3 a gate code for this name; '' turns Y3 off
python3 -I tools/lint_public_text.py --no-info                # the info lines left out, still counted
python3 -I tools/lint_public_text.py --list-codes             # the codes and their meanings
```

A path is taken from the root of the tree (`--root`, by default the tree the script lies in) and must lie inside it
and exist there: an absolute path, `..` or a path that climbs out (`src/../..`) is refused. A path holding no
tracked file reads nothing. `--gate` is accepted and changes nothing, so that a command line written before the
promotion still runs; Y3's kind is chosen by `--account` alone. `--no-info` leaves out only the `info` lines: Y3
under `--account` is an `error` line and is printed. `--message` checks its text alone: no path, `--gate`
or `--update-baseline` with it, and no mark and no baseline apply to the text; its findings are `error` lines named
`<FILE>:<line>` (`-:<line>` for the standard input), followed by `lint_public_text: the message <FILE>: <n> findings`.

The ctest `lint_public_text` (label `tools`) runs the tool over the tracked files of the source tree against its
baseline, under the default name (Y3 an information code), and fails on a new finding or a bad mark.

A run over the whole tree read its 19 455 tracked files, 3138 of them binary (33 MB), in 2.1 s on an Apple M2 Ultra
under a load average of 13, before Y3 came (three runs on 2026-11-10: 2.11 s, 2.05 s, 2.05 s). Y3 adds one more
search of each text file, about 0.2 s over the tree (interleaved runs with Y3 on and off, under a load average of 44
to 59), and none measurable on the binary files. On 2026-11-11, under a load average of 19 to 21, three runs over
the 19 460 tracked files took 2.28 s, 2.23 s and 2.17 s, one with `--account` 2.22 s, and a run over `docs/tools`
read 8 files in 0.04 s; under a load average of 28 earlier that day three runs took 26.35 s, 13.90 s and 12.64 s:
the time follows the machine's load more than the tool. Y3 tells a name inside a home path from one outside by one
walk over the line's or run's homes in the order they start, so its cost grows as O(n log n) in the line, however
many names and homes it holds: one line of 8000 homes of the account and 8000 names (263 KB) took 0.068 s, four
times the line of 2000 (the author's runs, under a load average of 8 to 12; the code before this walk took 3.6 s
there). The tool finds the lines, and in a binary file the runs of
printable bytes, that hold a word its expressions start from (`users`, `/home/`, `/tmp/claude-`, `.claude/projects/`,
the names of the two code hosts, the account's name, `gh-` in a commit's description, each in any case, and a `#`
before a digit) by a plain search at memory speed, and runs the expressions over those alone.

| Exit status | Meaning |
|---|---|
| 0 | Every finding of Y1 and Y2 marked or frozen, no bad mark, and no Y3 finding under `--account` (under the default name whatever Y3 found; the tree today); a `--message` text without a finding |
| 1 | A finding of Y1 or Y2 that no mark accepts and the baseline does not hold, a Y3 finding under `--account`, a bad mark, or a finding of `--message` |
| 2 | A bad call: an unknown option, an option without its value, an `--account` name Y3 cannot read, a path outside the root or that does not exist under it, `--update-baseline` with a path, `--message` with a path, `--gate` or `--update-baseline`, a message that cannot be read |
| 77 | The root is not the top of a git work tree (a directory inside one included): nothing lists its tracked files; the ctests take it as a skip |

## A finding

A finding is fixed in its file: a home path becomes `~/…`, `$HOME/…` or a placeholder name, the issue is named in
words, `LLVM issue 236815`, the account's name is taken out (from a tar seed's owner fields by
`tools/fuzz_seed_owners.py`, below). A text the tree must keep as it is — data of a standard or a third party — is
marked on its line, or frozen in the baseline where it can take no mark; a binary file takes no mark.

A mark accepts the findings of Y1 and Y2 of one line of a text file. It is a comment opened by any of `//`, `#`,
`/*`, `<!--`, `--` and `;`, the words `lint-public-text: ok` right after the opening (white space between) and after
them the reason (a closing `*/` or `-->` is not part of it). It covers its own line when that line holds a finding;
else, when the mark stands on a comment line, the first line below it that holds a finding, passing over the comment
lines without one (the rest of the comment, their text starting with `//`, `#`, `/*`, `*`, `<!--`, `--` or `;`)
and stopping at the first line that is none. It never covers a second line: each further finding needs a mark of its
own, and lines that only start like a comment (a Markdown list item or heading, a `#define`, a line starting `*p`)
are no comment one mark spans. A marked finding is counted as `marked` and printed in no mode. Three kinds of mark
are bad, each an `error` line that fails the run: a mark without its reason and a mark whose reason holds a finding
(it would accept itself), both of which accept nothing (the finding stays), and, on a run over the whole tree, a
mark that covers no finding. A run over paths does not report the third kind. No mark covers a Y3 finding: a mark
on a line whose only finding is Y3 covers nothing, so a run over the whole tree reports it as the third kind and
fails, the same under every account, under the default name and `--account` alike, and with Y3 off; a Y3 finding
on a line a mark covers for Y1 or Y2 is still reported. Nor does the account's name in a mark's reason make the
mark bad, since whether it does would hang on who runs the tool.

The baseline, `tools/lint_public_text_baseline.txt` (or the file `--baseline` names), freezes findings: one row a
finding, the code, the file's path and the first 16 hexadecimal digits of a SHA-256, separated by tabs, so the
baseline, itself a public file, never spells what it freezes. In a text file the hash is of the finding's line with
its white space collapsed; in a binary file, which has no lines, of the word `binary`, a NUL byte and the finding's
`<what>`, so a change elsewhere in the file leaves the row in force and one row freezes every place the spelling
stands. A row may end in a tab and a note, which `--update-baseline` keeps; a line starting with `#` is a comment. A
text file's hash is of the line, not of its number: an edit above the line leaves the row in force, a change of the
line's own text (beyond its white space) makes the finding new. Two equal lines of one file each need a row. A run
counts a frozen finding without printing it (`--baselined` prints it); on every run over the whole tree a row that
nothing matches any more is reported as a note on its file, with its code and hash, which leaves the exit status
alone, and is dropped by the next `--update-baseline`. `--update-baseline` rewrites the file from a run over the
whole tree, with a row for every finding of Y1 and Y2 no mark accepts; a Y3 finding gets no row in either kind, so
under `--account` it is still reported and fails that run and the next.

The tree's baseline holds two rows, the two findings of the tree when the codes came, both third-party data: a Y1 of
`tests/net/url_oracle.h`, generated by `tools/url_oracle.go` from the web platform tests' URL data, so a mark would
have to come from the generator; and a Y2 of `tools/public_suffix_list.dat`, the Public Suffix List's data, kept as
it is published and given no mark (DESIGN 1182).

## A home path in a fuzz seed

A fuzz seed cut from an object file compiled with debug information names the directory it was compiled in and the
paths of its sources, so a seed made in a work tree under a home directory carries the account's name, and so does
every seed the fuzzer made from it. A new seed compiled from the tree is compiled without the machine's paths, by
clang's `-fdebug-prefix-map=<the tree's root>=.` and `-fdebug-prefix-map=<the build directory>=build`. A seed that
holds such a path already is rewritten in place by `tools/fuzz_seed_paths.py`, which the three stacktrace harnesses
(`object_file`, `dwarf_info`, `dwarf_line`) name in their header:

```sh
python3 -I tools/fuzz_seed_paths.py --old-root ROOT FILE ...
```

`ROOT` is the root of the work tree the seed names, a home directory and a path past it, given on the command line
and written nowhere. Every place where it stands, and every place where a part of it from its start stands that
reaches past the home directory (a path the fuzzer cut short), is overwritten by a path of the same length that
names one directory, `/sgcl` followed by `/.` up to that length, so no offset, size or string length of the file
moves. A seed whose debug sections are compressed holds the path inside the compressed bytes, where no search sees
it: for each `FILE` with a sibling `FILE_zlib` or `FILE_zstd`, the script first checks that `llvm-objcopy
--compress-debug-sections` (Homebrew's LLVM, or the directory `SGCL_LLVM` names) makes that sibling of `FILE` as it
stands. It then makes the rewritten `FILE` and, by `llvm-objcopy` over the rewritten bytes, its siblings, all in
temporary files, and replaces them only when every one is made: each by a temporary file beside it renamed over it,
the write permission of each checked first, and a rename that fails puts the old bytes back on those already
replaced, so `FILE` and its siblings are all old or all new.

Before it writes a file, the script asserts the file's length kept, no byte outside the rewritten places changed and
a second run changing nothing, and checks that no home directory with a name is left (this lint's reading of a
binary file). A file where one is left, a home that `ROOT` does not start, is not written and neither are its
siblings: it gives the line
`<FILE>: error: <N> home paths are left that do not start with the old root; the file is left as it was`
(`N` the different spellings left), the script goes on with the next file, and the run ends with status 1. A file
written gives a line with the places rewritten, its size and `clean`, and each sibling made again a line of its own.
It exits with 0 when every file is clean, 1 when a file was left as it was, 2 on a bad call or a file it cannot
handle (no `--old-root`, a `ROOT` that does not start with a home directory and go past it, a file that cannot be
read or written, no `llvm-objcopy` where a sibling needs it, a sibling `llvm-objcopy` does not reproduce,
`llvm-objcopy` failing), which stops the run at that file, it and its siblings as they were, the files before it
already written. No `--old-root` prints the usage; every other end with status 2 prints
`<FILE>: error: <the reason>` on the standard error, never a traceback, and a `ROOT` refused so gives
`<FILE>: error: the old root starts with a home directory and goes past it`, the rule it fails. The 16 seeds of
`tests/core/fuzz/seeds/` that held the path were rewritten so, and the two compressed siblings among the seeds made
again (DESIGN 1182).

## An account's name in a tar seed

A tar archive names the owner of each entry in its ustar header: the user name (32 bytes at offset 265) and the group
name (32 bytes at offset 297). An archive made on a machine carries the account's name there, in every header, and
so does every seed made from it, plain or inside a compressed wrapper, where no search of the file's own bytes sees
it. Such a seed is rewritten in place by `tools/fuzz_seed_owners.py`:

```sh
python3 -I tools/fuzz_seed_owners.py [--name NAME] [--remake-wrapper] FILE ...
```

`NAME` is the account's name to take out, by default the environment's `USER`; the script prints it nowhere and
writes it nowhere. Every user or group name field that holds exactly `NAME` becomes `sgcl`, and the checksum of each
header so changed is written again in the layout the old one had. A `FILE` is a tar archive, a `tar_wrapped`
harness's input (one byte that chooses the wrapper, then the archive), or an archive inside a gzip, bzip2, xz, zstd
or lz4 wrapper, told by its first bytes. The wrapper is made again around the rewritten archive: gzip by zlib at
level 6 with the old header's fields, bzip2 at level 9, xz at its default, zstd and lz4 by their command-line tools
at their defaults, zstd told the archive's size. Before it touches a file, the script asserts that it makes the old
wrapper exactly from the old archive; a wrapper it does not reproduce is refused, unless `--remake-wrapper` is given,
which makes a new wrapper of the same archive whose bytes differ from the old.

Before it writes a file, the script asserts that the archive changed only in the owner fields it rewrote and in
those headers' checksums, that every rewritten checksum holds, that the new wrapper unwraps to the new archive and
that a second run changes nothing; and it checks that `NAME`, in any case, stands nowhere in the archive or in the
new file. A file where it still stands (in an entry's name or data, a PAX record) is not written: it gives the line
`<FILE>: error: the name stands in the archive outside the uname and gname fields; the file is left as it was`, the
script goes on with the next file, and the run ends with status 1. Each file written gives a line with its kind, the
headers rewritten, what was done with the wrapper and its size, such as the line of the seed `tar.gz`:
`<FILE>: gzip: 9 headers rewritten, wrapper made again (the old gzip wrapper reproduced first), 503 bytes`.
The new bytes go to a temporary file beside `FILE`, with its mode, renamed over it, so a file is the old one or the
new one whole; a file without write permission is refused before anything is written.

| Exit status | Meaning |
|---|---|
| 0 | Every file written, or left unchanged where no field held `NAME` |
| 1 | A file left as it was, `NAME` standing in it outside the owner fields |
| 2 | A bad call or a file it cannot handle: no file, no name (no `--name` and no `USER`), an unknown option, which print the usage; a file that cannot be read or written (no write permission), a file with no tar archive and no known wrapper, a header whose size field is not octal, a wrapper not reproduced without `--remake-wrapper`, no `zstd` or `lz4` where a file needs it, each of which prints `<FILE>: error: <the reason>` on the standard error, never a traceback, and stops the run at that file, which stays as it was, the files before it already written |

The six seeds of `tests/compress/fuzz/seeds/tar_wrapped/` that named the account were rewritten so (DESIGN 1193):
`plain_to_xz` and `plain_to_zstd`, where Y3 found the name in the file's own bytes, and `tar.gz`, `tar.bz2`,
`tar.lz4` and `tar.zst`, where it stood inside the compressed bytes (`tar.lz4` also once outside them); every old
wrapper was reproduced first.

## What it does not cover

- It cannot tell a real account's name from a made-up one: a name outside the list of examples is a finding until it
  is marked, frozen or, if the tree uses it as an example, added to the list; and a real account named like an
  example (`alice`, `u`, `x`) passes.
- Homes in other places are not read: `/root`, `/var/home`, `/export/home`, a network share's `\\host\Users\<name>`,
  an old Windows profile directory. The search for candidate lines ignores case, but the Unix forms are read in their
  case alone: `/users/<name>`, which reaches the same directory on macOS's file system, passes. A home after a
  directory or a host is passed by design, so `/Volumes/<disk>/Users/<name>` passes too.
- Outside a path, Y3 sees one name: the account's that runs the tool. Another person's or account's name (in a
  sentence, in an address of mail, in a machine's host name) is not seen, so a run on another machine or under
  another account looks for another name, and a run with Y3 off for none. The account's name in another spelling (a
  copyright line's first and last name), inside a longer word, or shorter than four characters is not seen either.
- A session's id outside a `claude-` directory of `/tmp`, and a path or a name built at run time, split over lines,
  joined from pieces of a string or encoded (percent-encoded, base64) are not seen.
- Y2 knows two code hosts: another host (Bitbucket, Codeberg, a project's own bug tracker or review site) and a
  reference in another form (an issue's number with the project's name in words beside a link) are not read. A bare
  `#N` and `GH-N` are read only in a commit's description.
- A line of a text file gives one finding a code: a second spelling on the line shows once the first is fixed or
  marked, and a mark accepts every finding of its line.
- The tool reads the work tree, not the index nor a commit: a staged text that differs from the work tree is not what
  it reads, a tracked file missing from the work tree is passed, a new file is read once `git add` tracks it, and the
  earlier versions in the history and the descriptions of commits are not read (the one description `--message` is
  given aside).
- In a binary file only printable ASCII is read: a path or a name in UTF-16 or another encoding that is not ASCII,
  and a path or a name inside compressed bytes (a compressed debug section, a member of an archive, a wrapped tar
  archive's owner fields, a PDF's compressed stream), are not seen; a run of printable bytes is read from at most
  4096 bytes before a word, so a spelling that starts further back is read only from there.
- A symbolic link is read as the path it points to; the file it points to is read only when it is tracked itself.
- A mark's reason is not judged: whether a text may stay is the review's.
- `tools/fuzz_seed_owners.py` rewrites only the user and group name fields of ustar headers that hold exactly `NAME`:
  the name in a PAX record or in an entry's name or data leaves the file as it was, with status 1; an archive of
  another kind (zip, 7z, cpio), a header without the ustar magic and a wrapper other than the five it knows (or two
  wrappers one in another) are refused with status 2.

## Its test

`tests/tools/lint_public_text_test.py`, the ctest `lint_public_text_test` (label `tools`), builds a scratch git work
tree whose files (C++, a page, CMake, Python, JSON, shell, `NOTICE`, a symbolic link, binary files) hold every
spelling of Y1 and Y2 and the forms each leaves, the exempt `DESIGN.md` at the root beside a `docs/DESIGN.md` that is
read, and an untracked file; the test spells nothing it checks in its own text, building each spelling from pieces.
It runs the tool over that tree and checks:

- a plain run: status 1, exactly the expected lines as `error` lines, no `info` line, no bad mark, the marks on the
  line, on a comment line above and in a page's comment covering one finding line each, the summary's counts, a
  binary file's findings by file, offset and count, a placeholder's home in another binary file passed, the binary
  files counted;
- `--gate` and `--no-info`: the same lines and status;
- a run over paths, and a missing path, an absolute path, `src/../..` and `..` refused with 2;
- the baseline: written, holding no spelling it freezes, the same with `--gate`, the next plain run clean, held over
  lines inserted above, a new finding failing alone, a fixed one a note, a binary file changed elsewhere still frozen
  and a new home in it failing alone;
- for Y1 and Y2, a new finding failing a plain run whose other findings are frozen, and passing once marked or frozen;
- the bad marks: a mark without its reason, a mark whose reason holds a finding, a mark with no finding, and a run
  over one file reporting the first two alone;
- `--message` on every strict form (`GH-N` in another case among them), a private path, a home after `-I`, a clean
  text, the standard input and an unreadable file;
- the calls refused with 2 and 77;
- Y3 under a made-up account's name, as the default name: its `info` lines alone, a name after a digit in a binary
  file counted, the exit status left alone, `--no-info` leaving its lines out but counting them, `root`, `runner`
  and a three-letter name turning it off with the note, without `USER` and `LOGNAME` the user record's name or Y3
  off with the note;
- Y3 under `--account`: the same findings as `error` lines and status 1 on Y3 alone, the name in another case the
  same name, `--no-info` hiding nothing, `root`, `runner` and a three-letter name a bad call with status 2,
  `--account ''` turning it off, `--account` choosing the name, `--update-baseline` freezing Y1 and no Y3 row and
  the next run failing on Y3 alone; `--message` not reading Y3 under either name;
- no mark for Y3: a scratch tree whose mark stands on a line whose only finding is Y3, run whole under the default
  name, under `--account`, under another account and with Y3 off, a bad mark and status 1 each time, Y3 still
  reported on the marked lines;
- Y3's cost, on a text line and on a binary run: the walk's steps counted at n and 4n entries (2000 and 8000)
  growing as the input, the time at 4n under 8 times the time at n (linear gives about 4), the names beside the
  homes found and none inside them;
- Y3's runs of its own: a Y2 finding frozen under another account still matched under the account;
- Y3 in ASCII alone: U+017F and U+212A in the place of `s` and `k` no spelling of a name, on both of the tool's ways
  of reading a line;
- `--list-codes`, Y1 and Y2 as gate codes and Y3 a gate code under `--account`, else information.

The binary files of the scratch tree include one whose printable run holds more than 4096 bytes before two words of
the search, so its findings' counts are checked exact. That is 88 checks, run in 4.3 s under a load average of 24
(2.5 s for the 49 checks before Y3, under a load average of 13). The test skips (77) on a machine without git, the
ctest `lint_public_text` where the source tree is no git work tree. `--tool PATH` runs another version of the tool on
the same tree; `--keep DIR` builds the scratch tree in `DIR` and leaves it there, removed otherwise.

```sh
python3 -I tests/tools/lint_public_text_test.py
```

`tests/tools/fuzz_seed_test.py`, the ctest `fuzz_seed_test` (label `tools`), runs both seed scripts on scratch files
in a temporary directory; the account names are made up and the home paths built from pieces, so the test holds
none whole. It checks:

- `tools/fuzz_seed_paths.py`: a seed naming the old root rewritten at its length, no home left, a second run
  changing nothing; a seed holding a home the old root does not start left as it was, with status 1;
- `tools/fuzz_seed_owners.py` on a tar archive whose headers name a made-up owner, plain, after the harness's one
  byte, and in gzip, bzip2, xz, zstd and lz4 wrappers: the owner rewritten, the entries and their data the same, the
  name nowhere in the archive or the file, only the owner fields and checksums changed, a second run changing
  nothing; a wrapper it does not reproduce refused with status 2 and the file as it was, made new with
  `--remake-wrapper`; the name in an entry's data leaving the file as it was with status 1; another owner left
  alone; no name refused with status 2; the name printed nowhere;
- the refusals: for each script a seed without write permission, and for `tools/fuzz_seed_owners.py` a header whose
  size field is not octal, each with status 2 and the file as it was; for `tools/fuzz_seed_paths.py`, through a
  stand-in `llvm-objcopy` that `SGCL_LLVM` names, a seed and its sibling rewritten together, the sibling made from
  the new seed, and, when the stand-in fails on the sibling or the sibling has no write permission, status 2 with
  seed and sibling as they were.

That is 43 checks, run in 1.4 s under a load average of 24. The test skips (77) without the `zstd` or `lz4` tool.
`--tools DIR` runs the two scripts of another copy of `tools/`; `--keep DIR` keeps the scratch files in `DIR`.

```sh
python3 -I tests/tools/fuzz_seed_test.py
```

## See also

- [The text-pattern lint of the rules](lint_rules_grep.md)
- [The tools](README.md)
