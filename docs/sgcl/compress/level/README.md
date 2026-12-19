[sgcl](../../README.md) › [compress](../README.md)

# sgcl::compress::level

```cpp
#include <sgcl/compress/level.h>   // or <sgcl/compress.h>

namespace sgcl::compress {
    class level;
}
```

`sgcl::compress::level` is how hard a compressor works, as zlib and Go count it: 0 stores the data as it is, 1 is the
fastest, 9 the smallest, 6 the default of every format of the module (and of zlib and Go); `huffman_only` codes the
bytes with no search for repeats (Go's `HuffmanOnly`), for data that has none worth the search, such as the residuals
of an image filter. An `int` converts to it, so the options of a format take `{.level = 9}`; a value outside those is
`std::invalid_argument`, and in a constant expression an error at compile time.

The level is read by the format it is given to. DEFLATE ([flate](../flate/README.md), [zlib](../zlib/README.md), [gzip](../gzip/README.md), a
zip entry, 7z's Deflate) has two encoders, described below. [lzma](../lzma/README.md) and [xz](../xz/README.md) take 0 to 9 as xz's
`-0` to `-9`, with their dictionaries and parsers, and refuse `huffman_only`, which is DEFLATE's.

## Rules

- **DEFLATE's levels are two encoders: levels 1–6 as Go's fast encoder, 7–9 chains of earlier positions; Go's 6 is this
  6.** Levels 1 to 6 look each position up in tables of the latest position under a hash of four bytes (and of seven
  from level 3), with no chains; the default, 6, is as fast as Go's default and a little smaller. Levels 7 to 9 walk the
  chain of earlier positions under a hash of three bytes, newest first, for at most the positions the level allows, and
  weigh a match against the next position's before they take it: about the size of zlib's 7 to 9
  ([flate](../flate/README.md) says where it differs). Levels 7 and 8 stay where zlib's are: 0.5 to 0.8 times Go's speed
  at the same level, with output 1 to 5 % smaller than Go's; level 9 runs at 1.04 to 2.7 times Go's speed. The default
  is a few per cent larger than zlib's 6, more on binary data (object files) than on text, at several times its speed
  ([benchmarks](../benchmarks.md)), so an archive of binaries that should be small asks for 7 to 9.

| Level | Encoder | Hashes | A position looks at | Lazy | Positions inside a match |
|---|---|---|---|---|---|
| 0 | stored blocks, straight from the input | — | — | — | — |
| 1 | table | 4 bytes, 2^14 | 1 candidate; a run of misses skipped faster | no | every 4th |
| 2 | table | 4 bytes, 2^15 | 1 candidate; misses skipped faster | no | every 2nd |
| 3 | table | 4 bytes 2^15, 7 bytes 2^15 | 2 candidates | no | every 2nd |
| 4 | table | 4 bytes 2^16, 7 bytes 2^15 | 2 candidates | the next position | all |
| 5 | table | 4 bytes 2^16, 7 bytes 2^16 | 2 candidates | the next position | all |
| 6 (default) | table | 4 bytes 2^16, 7 bytes 2^16 (2 a bucket) | 3 candidates | the next position | all |
| 7 | chains | 3 bytes, 2^16 | 192 of the chain | the next position, below a match of 64 | all |
| 8 | chains | 3 bytes, 2^17 | 1000 of the chain | the next position, below 258 | all |
| 9 | chains | 3 bytes, 2^17 | 4000 of the chain | the next position, below 258 | all |

- At 7 to 9 a search ends early at a match as long as DEFLATE holds (258 bytes) or the input allows. A match
  shorter than the level's mark (the Lazy column) is weighed against the longest match of the next position, whose
  search tries half the positions for each doubling of the length in hand: a longer one found, the byte goes out
  as a literal and the longer match is weighed in turn; none, the match is taken.
- At 7 to 9 a match of three bytes is taken only where its length and distance codes cost more than one bit less
  than its bytes as literals: priced by the codes of the block before (the fixed codes at a stream's start), then
  by the counts of the block's own symbols.
- Data an image filter left (PNG's rows) goes through the same search at 7 and up, its matches of up to 9 bytes
  priced so: such data makes the literals' codes short. The table levels take it as any data. PNG's encoder writes
  at 7 unless asked.
- A level's output is at most 1 % larger than the level's below it, from 1 to 9 on text, binary data and PNG's
  filtered rows, and from 6 to 9 on data that repeats at a period a little past a chain level's probes (rows of a
  gradient, lines of spaces): tests hold both; 9 may come out a fraction of a per cent larger than 8. Two kinds of
  data fall outside. Rows longer than about 260 bytes that differ only in their first bytes, such as PNG's
  Sub-filtered rows of a vertical gradient wider than about 90 pixels, come out 13 to 16 % larger at 7 to 9 than
  at 6, as at zlib's 7 and 9 (128 rows of 340 pixels: 992 bytes against 860; of 1360: 1408 against 1243): the
  parse takes the longest match, a far one, where a shorter near one would cost fewer bits. zlib's 8 stops its
  search sooner on such rows and is smaller (867 pixels: 1057 bytes against 1203), and through PNG's encoder 9 may
  come out up to 3.3 % above 8 on them (a striped vertical gradient of 340 by 256 pixels: 1428 bytes against
  1383). Lines of spaces come out 2.7 % larger at level 3 than at 2 (1024 lines of 255 spaces and an `x`: 1645
  bytes against 1602).
- The time grows with the level, but on data that hardly compresses (files compressed already) 7 measures slower
  than 8 and 9.
- Level 0 of DEFLATE stores the data in blocks as it is; level 0 of LZMA is not "stored", it is the fastest LZMA.
- A level is one `int`, trivially copyable.

## How it works

At levels 7 to 9 every position of the input is searched at most once: a position inside a match taken is not
searched, and the next position, once searched to weigh a match against it, is not searched again. A search does
at most the work of trying the level's positions of its chain (192, 1000, 4000). Where the position to match
starts a run of one byte, a run of that byte on its chain is tried only at its one position that can match past
the run being matched, and the rest of it is stepped over by reading its bytes, counted against the same bound:
its first few bytes as much as positions tried, each byte past them a small part of one. So a long run neither
uses up a search nor keeps it from the match one period back (rows of a gradient, lines of spaces). The work per
byte of input is so bounded by the level whatever the data — runs of one byte, text of a few words repeated,
noise — and grows linearly with the input; text that repeats at many distances is where the chains are longest
and 8 and 9 slowest, and a run of one byte longer than 258 bytes ends each search at once, at a match of 258
bytes. The prices of the short matches are worked out again as a block grows, often at its start and then at
fixed intervals of symbols, each time at a fixed cost: a constant share of each symbol's time.

An encoder's memory is set by its level, never by the length of its input: a window of 96 KB (32 KB of history and
64 KB of input), the heads of the chains (256 KB at 7, 512 KB at 8 and 9), a link for each position of the history
(128 KB) and a block's symbols (up to 64 KB), about 0.55 MB at 7 and 0.8 MB at 8 and 9, against 0.9 MB at the
default 6; an input whose size the encoder is told in advance, shorter than that (PNG's rows of a small image), gets
tables of its size. How a thread keeps its encoders is the module's [rule 4](../README.md#the-rules).

## Member objects

| Constant | Description |
|---|---|
| `store` | 0: the data stored as it is |
| `fastest` | 1 |
| `standard` | 6: the default |
| `smallest` | 9 |
| `huffman_only` | -2: the bytes coded with no search for repeats (DEFLATE only) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](level.md) | the default level, 6, or the one given |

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
    string text = string("the same words, the same words again and again. ").repeat(2000);
    println("{} bytes", text.size());
    for (int n : {0, 1, 6, 9, compress::level::huffman_only}) {
        println("level {}: {}", n, compress::flate::compress(text, {.level = n}).size());
    }
}
```

Output:

```text
96000 bytes
level 0: 96010
level 1: 987
level 6: 331
level 9: 331
level -2: 45648
```

## See also

- [flate](../flate/README.md), [zlib](../zlib/README.md), [gzip](../gzip/README.md): DEFLATE
- [lzma](../lzma/README.md), [xz](../xz/README.md): xz's levels
- [benchmarks](../benchmarks.md): the levels against zlib and Go
- [sgcl::compress](../README.md)
