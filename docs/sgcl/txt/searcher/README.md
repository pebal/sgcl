[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::searcher

```cpp
#include <sgcl/txt/search.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class searcher
    : public mixin::matcher<searcher> {
    public:
        using families = sgcl::families<family::matcher>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::searcher` is a pattern of bytes prepared once, the counterpart of `std::boyer_moore_horspool_searcher`.
The pattern is looked at once; after that a pattern of up to 64 bytes is found by comparing sixteen positions of the
text at a time, and a longer one by Boyer–Moore–Horspool, in about *n/m* steps on ordinary text. It is for the loop
that looks for the same thing in many texts: a single search is what `find` of a [string](../../core/string/README.md) is for.
The search of a [regex](../regex/README.md) jumps to the places its literal run stands through the same table of skips.

The bytes are safe to search. UTF-8 synchronises itself: the first byte of a character cannot appear inside
another one, so a match of valid UTF-8 inside valid UTF-8 always begins on a character, and no test for that is
needed. A search blind to case is [find_fold](../find_fold.md) and [fold_searcher](../fold_searcher/README.md), one blind to the
way a text was written [find_normalized](../find_normalized.md).

## Rules

- A handle of one word to the pattern and its table, shared by copying ([operator==](operator_cmp.md) says whether
  two are one); a moved-from searcher is the same searcher, a move of the word being a copy. It takes part in the
  atomics by its word ([atomic](../../core/atomic-handle/README.md)), `atomic<txt::searcher>` and
  `atomic_ref<txt::searcher>`, compared by identity.
- **The empty handle.** A default-constructed searcher holds none (`!s`): `operator bool` and `==` work on it, and
  every other operation throws `std::logic_error` ("sgcl::txt::searcher: an operation on an empty handle
  (default-constructed)") at the call. A searcher is given to it by an assignment.
- Nothing in it changes after it is built: one searcher may be used by any number of threads at once.
- Every member that takes a text only reads it, and takes it in one form, a [string_view](../../core/aliases.md),
  the standard's view, and reads it where it lies, a string or a slice at no barrier: a string or a piece of one, a
  `std::string`, a literal, a `const char*` or `char*`, each up to its NUL; a null pointer or an array without a NUL
  is no text there, as for `std::string_view`.
- The search is held to `std::string_view::find` over **4000 random texts and patterns** over a small alphabet,
  where matches and near misses are frequent, each from two starting positions, and over **600 texts of up to 300
  bytes** with patterns of 2 to 71 bytes, from every starting position.

## How it works

The constructor makes one managed object, which holds a copy of the pattern and the table of 256 skips; a copy of
the searcher shares it. A search allocates nothing, and `count` reads the pattern and the table once for the whole
text, not once per match.

A pattern of 2 to 64 bytes is looked for sixteen starting positions at a time: a position is a candidate when the
text holds the pattern's first byte there and its last byte where the pattern would end, both tested for all
sixteen positions by one vector comparison each (NEON or SSE2, which every target of the library has), and only a
candidate is compared byte by byte. The last few positions of the text, fewer than a block, and a pattern of one
byte or of more than 64 go to the table of skips (a single byte to `memchr`). On a target without vectors every
pattern goes to the table.

Making a searcher is the costly step: make one for a pattern and reuse it for every text, rather than one per
search, which leaves an object of the pattern's size plus about half a kilobyte to the collector each time.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](searcher.md) | a searcher that holds none, or prepares the pattern |
| `(destructor)` | drops the pattern |

#### Search

| Function | Description |
|---|---|
| [find](find.md) | the byte position of the first occurrence at or after a position |
| [contains](contains.md) | checks whether the pattern occurs in the text |
| [count](count.md) | the number of occurrences that do not overlap |

#### Observers

| Function | Description |
|---|---|
| [pattern](pattern.md) | the pattern searched for |
| [operator bool](operator_bool.md) | whether the searcher holds a pattern |

#### From txt::mixin::matcher

`searcher` declares [family::matcher](../family/matcher.md), the patterns prepared once and asked of many texts,
and derives its provider ([mixin::matcher](../mixin/matcher/README.md)). The mixin's
`contains` is hidden by the class's own [contains](contains.md), which compares the position `find` gives with
`npos`.

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two searchers share one prepared pattern |

## Complexity

Building the table is linear in the length of the pattern. A search takes about *n*/16 steps for a pattern of up to
64 bytes and about *n/m* for a longer one on ordinary text, and *n·m* at worst.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string text = "Ala ma kota, a kot ma kota";
    txt::searcher kota("kota");
    println("{}, {}, {} razy", kota.find(text), kota.find(text, 8), kota.count(text));
}
```

Output:

```text
7, 22, 2 razy
```

## See also

- [fold_searcher, normalized_searcher](../fold_searcher/README.md): a pattern prepared for a search blind to case or to
  how a text was written
- [regex](../regex/README.md): a pattern matched in one pass
- [string](../../core/string/README.md): `find` for a single search
- [family::matcher](../family/matcher.md),
  [mixin::matcher](../mixin/matcher/README.md): the family it declares and its provider
