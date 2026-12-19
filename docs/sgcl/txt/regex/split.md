[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::split

```cpp
vector<string_slice> split(const string& text, size_t limit = 0) const;          // (1)
vector<string_slice> split(const string_slice& text, size_t limit = 0) const;    // (2)
```

Returns the pieces of the text between the matches of the pattern, as slices of it: Python's `re.split` without the
groups. A text with no match is one piece, the whole of it; a match at an edge leaves an empty piece there. A match of
no width splits too, and the search moves on by one code point, which stays in the next piece. Go's `Split` leaves
out some of the empty pieces around a match of no width: `x*` over `"aż"` is `["a", "ż"]` there, `["", "a", "ż", ""]`
here and in Python.

1. The text is a [string](../../core/string/README.md), taken whole as a slice of itself and split as (2) splits it:
   the same object, nothing copied. A literal, a pointer up to its NUL, a `std::string` or a text with only an
   `as_string()` comes here as a string made once at the call, which the pieces with characters hold; a
   `std::string_view` comes as the copy the call spells, `string(view)`.
2. The text is a [slice](../../core/slice/README.md), as [find](find.md) takes it, and the pieces with characters
   hold it: they are slices of its object, nothing copied.

- (1–2) A text of [family::text](../../core/family/text.md) with an `as_slice()` of its own converts to both and makes
  the call ambiguous: it is written `re.split(x.as_slice())`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |
| `limit` | the most pieces to give, the last of them the whole rest of the text; `0` is no limit |

## Return value

The pieces, in the order of the text; at least one.

## Complexity

A search a match, as [all](all.md) walks them: linear in the length of the text times the length of the pattern
when each search stops at its match, quadratic in the length of the text at worst
([Complexity](README.md#complexity)).

## Exceptions

`std::logic_error` on an empty regex (default-constructed).

## Notes

Every piece but an empty one is a [slice](../../core/slice/README.md) that holds the text's object: such pieces
outlive the string they were cut from, with no copy of their bytes. An empty piece is the empty slice, holding nothing
(its `owner()` and `data()` null), as every empty piece of a slice is ([subslice](../../core/slice/subslice.md)).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex comma("\\s*,\\s*");
    println("{}", comma.split("jabłka , gruszki,śliwki ,"));
    println("{}", comma.split("a, b, c, d", 2));
    println("{}", txt::regex("x*").split("aż"));
}
```

Output:

```text
["jabłka", "gruszki", "śliwki", ""]
["a", "b, c, d"]
["", "a", "ż", ""]
```

## See also

- [replace](replace.md): the matches replaced
- [all](all.md): the matches themselves
- [sgcl::txt::regex](README.md)
