[sgcl](../../README.md) › [compress](../README.md) › [zstd](../zstd/README.md)

# sgcl::compress::zstd::level

```cpp
#include <sgcl/compress/zstd.h>   // or <sgcl/compress.h>

namespace sgcl::compress {
    class zstd {
    public:
        class level;
    };
}
```

`sgcl::compress::zstd::level` is how hard zstd's compressor works, on zstd's own scale: 1 to 19 as the command's
`-1` to `-19` (3 the default), 20 to 22 as `--ultra -20` to `-22` (a window of up to 128 MB, which a reader must hold),
and a negative level -N as `--fast=N`: the fastest finder stepping over more of the data after misses, the literals
left raw. An `int` converts to it, so the options take `{.level = 19}`; a value outside those is
`std::invalid_argument`, and in a constant expression an error at compile time. 0, which libzstd reads as 3, is not a
level here: the type has a default instead. It is not [compress::level](../level/README.md), whose 0 to 9 and default
6 are DEFLATE's and LZMA's: zstd's levels mean what zstd's mean.

## Rules

- Each level is a finder of matches with zstd's parameters for it (How it works): 1 and 2, and the negative levels,
  one table; 3 and 4 a long table and a short one; 5 to 12 rows of the last positions under a hash, with none, one or
  two bytes of lookahead (greedy, lazy, lazy2); 13 to 15 the same lookahead over a binary tree of the window; 16 to 22
  an optimal parser over the tree.
- From 1 to 19 the output shrinks on prose and source text, though not at every step: a level's frame may come out a
  little larger than the level below's, by at most 1 % (measured up to 0.09 % on 4 KB of source, 10 over 9, and none
  from 256 KB of prose or source on), and the time grows; the decoder's speed is about the same for every level, a
  little faster at the higher ones. On records of one repeating shape (log lines, JSON items differing in a few digits,
  a padded field) the order does not hold: a lower level may give a much smaller frame, as libzstd's does there (How it
  works).
- A level is one `int`, trivially copyable.

## How it works

**1 and 2, and the negative levels.** One table holds, under a hash of a position's first bytes, the last position
where they stood, and the offset of the last match is tried beside it. After a miss the encoder steps on by a stride
that grows by one every 64 probes since the last match, so a run of misses over L bytes takes about sqrt(128 L)
probes: data that does not repeat costs fewer probes the longer it goes, and enough of them still land in it that a
later copy of it is found. A match makes the stride its start again. Levels 1 and 2 start every run at 1, a negative
level -N at 1 + (N - 1) / 2 bytes: -1 and -2 at 1, so they write the same frame, -5 at 3, -64 at 32, and `fastest`
at 65536, about two probes a block of 128 KB, so that its output is nearly its input. A level that starts above 1
(-3 and below) can miss a copy of data that does not compress: a copy whose run of misses begins fewer bytes after
its source's run than the start is not found while neither run meets a match. Over 60 inputs of noise of 1 KB to
300 KB stored twice (the package's measuring run of DESIGN 1173, round 3) -8 missed 6 copies and -64 10, where
libzstd missed 12 and 20; levels 1 to 4, -1 and -2 missed none of 300. The negative levels also leave the literals
raw. The table is 2^hashLog positions of 4 bytes: 32 KB at level 1 and below, 256 KB at 2.

**3 and 4.** Two tables, one under a hash of eight bytes and one of five; a match of the short one is weighed against
a longer one the long table finds a byte on, and the stride after a miss starts at 1 and grows by one every 128
probes. The tables are 768 KB at level 3 and 2 MB at 4.

**5 to 12: the rows.** The table is cut into rows of 16, 32 or 64 entries, each a position and an 8-bit tag of its
hash; a search tries the entries of its row whose tag agrees, newest first, 8 at levels 5 and 6 and up to 64 at 12
(zstd's 2^searchLog, at most the row). Behind a match of more than 128 bytes only its first 32 and its last 16
positions go into the rows, so a long run costs the rows a bounded number of entries. The rows hold 5 bytes an
entry: 2.5 MB at levels 5 and 6, 5 MB at 7 and 8, 10 MB at 9, 20 MB at 10 and 11, 40 MB at 12.

**5 to 15: the parse.** A match is weighed by the bytes it covers less the bits its offset costs, nothing for one of
the three offsets the decoder keeps, which are tried at every search beside the finder's match. Level 5 (greedy)
takes the best at once, and right after a match it first takes the last offset again a byte on, before any search.
Levels 6 and 7 (lazy) also weigh the best a byte on, 8 to 15 (lazy2) two bytes on as well, and move there where the
gain is larger than the literals the move leaves behind. After a miss the parse steps on further the longer the run
of literals. The weighing is local: on records of one repeating shape the lazy parse may take a match of no literals
whose distance then changes with every record, where the greedy one keeps a repeated offset with one literal, so that
level 6 comes out larger than 5 there: on the 64 KB of JSON items that differ in a few digits of
`tests/compress/zstd.cpp` (`GreedyKeepsTheRepeatOnRecords`), 3143 bytes against 2572, 22 % more. At 13 to 15, behind
a match of more than 64 bytes only its first 32 and its last 16 positions go into the tree, each costing a walk: 7 to
15 % fewer instructions on 1 MiB of prose or source and 5 MB of a program, for frames up to 0.20 % larger at the
level's window and up to 0.67 % at a smaller one (1 MiB of prose 0.43 to 0.59 % larger with a window of 2 to 8 KB, 4
KB of source 0.67 % with one of 1 KB).

**13 to 22: the tree.** The tree orders the window's positions by their first 1024 bytes. A walk compares a candidate on
at most those 1024 bytes and its steps on 16 KB in all; a candidate equal on all 1024 ends the walk, the position taking
its place in the tree. A position that is a copy of an earlier one gets no node of its own, up to 256 after a node, by
the longest match the node's walk met: inside a run (a match overlapping itself, its bytes repeating every distance) the
positions more than 192 bytes before the end of what the walk proved, and at any other distance only where the match is
equal on all 1024 bytes, the walk then comparing on up to 256 bytes past them. What the walk proved at that distance is
kept as the run: a later walk compares a candidate at that distance from the run's end, and a search at a position left
out gets the match at that distance without a compare. A copy that agrees on fewer bytes keeps its node: its positions
are the sources the next record of a padded field needs (leaving out those agreeing on 512 bytes and more made the
frames of such records 5 to 17 % larger at 13 to 22). So a walk takes at most zstd's 2^searchLog steps and compares at
most 17.25 KB, and a run, a period or a repeated block costs work linear in the input: a period of 639 bytes to 40 KB
after noise takes a walk a position over its first period and then at most one every 16 positions, the work of all walks
(a step, or 8 bytes compared) below two a byte of the input. The cap costs up to 0.02 % of the frame on source text, up
to 0.4 % on repeated records and up to 4.4 % on records with a padded field longer than 1 KB.

**16 to 22: the optimal parse.** The parse prices every way through a stretch of up to 4096 positions, a literal from
the position before or a match from an earlier one, and takes the cheapest path, read back from the stretch's end. The
prices are in 1/256 bits from statistics of the blocks before, a position's price holding the length code of the
literals pending there (a match's position the code of none, which the next literal replaces), so that no price falls
below 0 on the way. A frame's first block starts from its own literals and fixed counts of the codes, weighed eight
times a sequence of the block; a later block from a quarter of the counts before it and each sequence of the block
before once. The block's own sequences are added as they are taken, and at the end of a stretch where eight or more
were added the prices are made again. A code's price from the counts is at most 5 bits, and a sequence costs its
codes alone: the block refines the prices without locking them onto its first choices. With the start weighed as one
sequence, the prices lock on records of one shape: at level 19, 1 MiB of log records came out at 16995 bytes, where
it takes 15923 (libzstd 15881), and the 64 KB of JSON items above at 4045 bytes, where it takes 2916 (libzstd 2898;
the frames without their checksum). With each sequence counted twice, no cap and two bits more a sequence, the parse
kept a block's first choices for the next: 512 KiB of an archive's symbol table (8-byte records, a value constant
over runs of records before one rising record by record) came out at 1.3 times libzstd's frame at 18 to 22 with a
window of 1 KiB, where it takes 1.01. The cap has a price on records of one shape: the JSON items above come out up to
12 % larger with a window of 32 KB than with no cap, the log records up to 10 % with one of 2 KB, at most 1.28 times
libzstd's frame; with no cap the frames of a level are 1.8 to 3.3 % larger in the geometric mean. The weight costs a single block of text or
source up to 0.68 % at 16 to 18 and 0.23 % at 19 to 22, and 1 MiB of them up to 0.20 %. A match of the level's
target length, or one reaching the stretch's end, is taken at once. 16 and 17 do not search at a position whose
successor the stretch already reaches as cheaply: searching every position takes 6 to 33 % more instructions, for
frames of prose and source up to 0.18 % smaller and of log records 9 to 12 % larger, in the mean over the windows. 19 to 22 parse a first block of
more than 512 bytes once to learn from before they parse it for good: 0.06 to 0.17 % smaller on 1 MiB of prose, source or a program for 1.08 to 1.11 times the instructions, 0.24 to 3 % on 4 and 64 KB for 1.92 to 1.98 times. On an archive's symbol table at the
level's window the frames of 18 to 22 stay at 1.03 to 1.08 times libzstd's: within its first 32 KB the parse settles
on two literals and a match of 6 bytes a record, where the lazy parse of 13 takes one literal and 7 bytes, and a match
one byte longer is then priced above the literal it saves.

The tables of every level are made for the input: one smaller than the level's window gets a window and tables no
larger than it needs.

## Member objects

| Constant | Description |
|---|---|
| `fastest` | -131072: `--fast=131072`, the least work: about two probes a block, the output nearly the input |
| `standard` | 3: zstd's default |
| `smallest` | 19: the most without `--ultra` |
| `ultra` | 22: `--ultra -22`, a window of 128 MB |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](zstd-level.md) | the default level, 3 (`level::standard`), or the one given |

#### Observers

| Function | Description |
|---|---|
| [value](value.md) | the level as an `int` |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | the same level |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = string("the same words, the same words again and again. ").repeat(200);
    for (int l : {-10, 1, 9}) {
        println("level {}: {} bytes", l, compress::zstd::compress(text, {.level = l}).size());
    }
}
```

Output:

```text
level -10: 116 bytes
level 1: 56 bytes
level 9: 55 bytes
```

## See also

- [zstd::options](../zstd-options.md): where it is given
- [compress::level](../level/README.md): the level of DEFLATE and LZMA
- [sgcl::compress::zstd](../zstd/README.md)
