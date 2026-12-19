[sgcl](../../README.md) › [txt](../README.md) › [collated_matches](README.md)

# sgcl::txt::collated_matches::collated_matches

```cpp
collated_matches() noexcept;                                                                       // (1)
collated_matches(const collator& by, const string_slice& text, const string& pattern) noexcept;    // (2)
collated_matches(const collator& by, const string_slice& text, searcher_type pattern) noexcept;    // (3)
collated_matches(const collator& by, const string& text, const string& pattern) noexcept;          // (4)
collated_matches(const collator& by, const string& text, searcher_type pattern) noexcept;          // (5)
```

Constructs the range of the occurrences of a pattern in a text by a collator: weighs the text once and keeps its
elements with the text and the pattern in one tracked object.

1. An empty range: an empty text and an empty pattern under the root collator, held as the other constructors
   hold theirs.
2. A text as a [string_slice](../../core/slice/README.md), a string or a piece of one, and a pattern as a string,
   weighed here.
3. A text as a slice and a pattern weighed once before; one weighed by another collator is weighed again here, with
   `by`.
4. A text that is a [string](../../core/string/README.md), taken whole as a slice of itself and held as (2) holds it:
   the same object, nothing copied. A literal text with a literal pattern comes here.
5. A text that is a string and a pattern weighed once before, as (3).

- (2–3) The range holds the slice as it is, with the object its bytes lie in, nothing copied: the occurrences are
  slices of that object, the positions the iterator answers are bytes of the slice, and [text](text.md) is the slice.
- (4–5) A literal or another array of `char` comes here as a string made once at the call, which the range holds,
  read up to its first NUL or its end, never past it; a `char*` or a `const char*` up to its NUL (a null pointer the
  empty text); a `std::string` is copied into that string; a `std::string_view` does not convert by itself and comes
  as the copy the call spells, `string(view)`. A text of [family::text](../../core/family/text.md) with an
  `as_slice()` of its own converts to both a string and a slice and makes the call ambiguous: it is written
  `txt::collated_matches(by, x.as_slice(), pattern)`.

## Parameters

| Parameter | Description |
|---|---|
| `by` | the collator whose equality the search counts by |
| `text` | the text to search, UTF-8 |
| `pattern` | the pattern to look for |

## Complexity

- (1) Constant.
- (2–5) Linear in the length of the text, and of the pattern where it is weighed here.

## Exceptions

None. A text converted to a string at the call throws `length_error` there, before the constructor runs, when it is
longer than 4294967295 bytes, the most a [string](../../core/string/README.md) holds.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::collator primary{txt::strength::primary};
    txt::collated_searcher lodz(primary, "lodz");
    for (string line : {"Łódź, Lodz", "do Łodzi", "LÓDŹ"}) {
        print("{} ", txt::collated_matches(primary, line, lodz).count());
    }
    println();
}
```

Output:

```text
2 1 1 
```

## See also

- [begin](begin.md): the first occurrence
- [sgcl::txt::collated_matches](README.md)
