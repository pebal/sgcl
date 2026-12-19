[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::grapheme_start

```cpp
#include <sgcl/txt/segment.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    size_t grapheme_start(string_view text, size_t pos) noexcept;
}
```

Returns the start of the grapheme that holds the byte position `pos`, by [UAX
#29](https://www.unicode.org/reports/tr29/): `pos` itself when it is a boundary. It puts a position that fell inside a
character, a byte of a code point or a code point of a grapheme, back on the character's start, so a cursor never
stands in half a character. A position past the end is the end.

The text is only read, so it is taken as a [string_view](../core/aliases.md), the standard's view, and read where it
lies, with nothing copied: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`,
each up to its NUL. A null pointer and an array without a NUL are not texts here, as for `std::string_view`. A
string or a slice passed costs no barrier at the call: its data and size are read.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |
| `pos` | a byte position in it |

## Return value

The byte position of the start of the grapheme that holds `pos`; the size of the text when `pos` is at or past its
end.

## Complexity

Constant for text of practice: the boundaries are found from the nearest place before `pos` where one is certain
whatever came before it (the code point before, in nearly every text), the rules of UAX #29 running forward from
there. Linear in the cluster around `pos`, and in a run of regional indicators (flags), whose pairs are counted from
the run's start.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string s = "ae\u0301\U0001F1F5\U0001F1F1";  // a, e and an acute, a flag
    for (size_t pos : {0, 1, 2, 3, 4, 7, 11, 20}) {
        print("{}->{} ", pos, txt::grapheme_start(s, pos));
    }
    println();
}
```

Output:

```text
0->0 1->1 2->1 3->1 4->4 7->4 11->4 20->12 
```

## See also

- [grapheme_next](grapheme_next.md), [grapheme_prev](grapheme_prev.md): the cursor moved
- [graphemes](graphemes/README.md): the graphemes of a text
- [txt](README.md)
