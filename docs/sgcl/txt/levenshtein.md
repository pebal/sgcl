[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::levenshtein

```cpp
#include <sgcl/txt/distance.h>   // or <sgcl/txt.h>

size_t levenshtein(string_view a, string_view b, const distance_options& o = {});
```

Returns the Levenshtein distance of the texts: the fewest insertions, deletions and substitutions of single units
that turn one into the other. A unit is a code point (a byte that is not UTF-8 is one of its own), or a byte with
`o.bytes`; a common start and end of the two texts are set aside first.

## How it works

Myers' bit-parallel algorithm: a machine word holds 64 units of the shorter text, and a step takes a unit of the
longer. The steps read rows of ⌈m/64⌉ words, a row for a unit, the bits of the places of the shorter text where the
unit stands. Where the units are bytes (with `o.bytes`, or when both texts are ASCII), a shorter text of up to 256 of
them has a row for every byte value, 8 KB at most, freed when the call returns, and a longer one a row for each
distinct byte it holds, 256 at most. Where they are code points, a row for each distinct unit of the shorter text,
the most frequent first, within max(1 MB, 16 bytes a unit); a unit past them is laid into a row when the longer text
asks for it, which costs no more than the step.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the texts |
| `o` | the [distance_options](distance_options.md): a cutoff, bytes as units |

## Return value

The distance, or `o.max + 1` when it is larger than `o.max` (found without measuring when the lengths alone differ
by more).

## Complexity

O(⌈m/64⌉·n) time, m the units of the shorter text and n of the longer; O(m) memory beside the rows of
[How it works](#how-it-works).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{}", txt::levenshtein("kitten", "sitting"));
    println("{}", txt::levenshtein("zażółć", "zazolc"));
    println("{}", txt::levenshtein("zażółć", "zazolc", {.bytes = true}));
    for (const char* word : {"color", "colour", "collar", "cooler"}) {
        println("{} {}", word, txt::levenshtein("colour", word, {.max = 1}) <= 1);
    }
}
```

Output:

```text
3
4
8
color true
colour true
collar false
cooler false
```

## See also

- [osa_distance](osa_distance.md)
- [damerau_levenshtein](damerau_levenshtein.md)
- [lcs_length](lcs_length.md)
- [diff_chars](diff_chars.md)
- [sgcl::txt](README.md)
