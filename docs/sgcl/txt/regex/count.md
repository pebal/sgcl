[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::count

```cpp
size_t count(string_view text) const;
```

Counts the matches of the pattern in the text, never overlapping: the matches [all](all.md) walks, walked and
counted, not stored. A match of no width counts, and moves the search on by one code point.

The text is only read, so it is taken as a [string_view](../../core/aliases.md), the standard's view, and read where
it lies: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. A
null pointer and an array without a NUL are not texts here, as for `std::string_view`. Counted where it lies:
nothing is copied and no match is kept. A string or a slice passed costs no barrier at the call: its data and size
are read.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |

## Return value

The number of matches.

## Complexity

A search a match, as [all](all.md) walks them: linear in the length of the text times the length of the pattern
when each search stops at its match, quadratic in the length of the text at worst
([Complexity](README.md#complexity)).

## Exceptions

`std::logic_error` on an empty regex (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{}", txt::regex("\\bkot\\b").count("kot, kotek i kot"));
    println("{}", txt::regex("x*").count("abc"));  // the four empty places
}
```

Output:

```text
2
4
```

## See also

- [all](all.md): every match, as a range
- [sgcl::txt::regex](README.md)
