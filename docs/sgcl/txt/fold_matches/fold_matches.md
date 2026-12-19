[sgcl](../../README.md) › [txt](../README.md) › [fold_matches](README.md)

# sgcl::txt::fold_matches::fold_matches

```cpp
fold_matches() noexcept;                                                   // (1)
fold_matches(const string_slice& text, const string& pattern) noexcept;    // (2)
fold_matches(const string_slice& text, searcher_type pattern) noexcept;    // (3)
fold_matches(const string& text, const string& pattern) noexcept;          // (4)
fold_matches(const string& text, searcher_type pattern) noexcept;          // (5)
```

Constructs the range of the occurrences of a pattern in a text: maps the text once — folds it for `fold_matches`,
decomposes it for `normalized_matches`, whose constructors are the same — and keeps it with the text and the
pattern in one tracked object.

1. An empty range: an empty text and an empty pattern, held as the other constructors hold theirs.
2. A text as a [string_slice](../../core/slice/README.md), a string or a piece of one, and a pattern as a string,
   mapped here.
3. A text as a slice and a pattern mapped once before, a [fold_searcher](../fold_searcher/README.md) or a
   [normalized_searcher](../fold_searcher/README.md).
4. A text that is a [string](../../core/string/README.md), taken whole as a slice of itself and held as (2) holds it:
   the same object, nothing copied. A literal text with a literal pattern comes here.
5. A text that is a string and a pattern mapped once before, as (3).

- (2–3) The range holds the slice as it is, with the object its bytes lie in, nothing copied: the occurrences are
  slices of that object, the positions the iterator answers are bytes of the slice, and [text](text.md) is the slice.
- (4–5) A literal or another array of `char` comes here as a string made once at the call, which the range holds,
  read up to its first NUL or its end, never past it; a `char*` or a `const char*` up to its NUL (a null pointer the
  empty text); a `std::string` is copied into that string; a `std::string_view` does not convert by itself and comes
  as the copy the call spells, `string(view)`. A text of [family::text](../../core/family/text.md) with an
  `as_slice()` of its own converts to both a string and a slice and makes the call ambiguous: it is written
  `txt::fold_matches(x.as_slice(), pattern)`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text to search, UTF-8 |
| `pattern` | the pattern to look for |

## Complexity

- (1) Constant.
- (2–5) Linear in the length of the text, and (2), (4) of the pattern.

## Exceptions

None. A text converted to a string at the call throws `length_error` there, before the constructor runs, when it is
longer than 4294967295 bytes, the most a [string](../../core/string/README.md) holds.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::fold_searcher ss("SS");
    for (string t : {"Straße", "Klasse", "Rose"}) {
        print("{} ", txt::fold_matches(t, ss).count());
    }
    println();
    string log = "błąd: X; BŁĄD: Y";
    auto found = txt::fold_matches(log.as_slice(6), "błąd");
    for (auto it = found.begin(); it != found.end(); ++it) {
        println("[{}] at {} of [{}]", *it, it.pos(), found.text());
    }
}
```

Output:

```text
1 1 0 
[BŁĄD] at 5 of [: X; BŁĄD: Y]
```

## See also

- [begin](begin.md): the first occurrence
- [sgcl::txt::fold_matches, normalized_matches](README.md)
