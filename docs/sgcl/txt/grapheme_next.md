[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::grapheme_next

```cpp
#include <sgcl/txt/segment.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    size_t grapheme_next(string_view text, size_t pos) noexcept;
}
```

Returns the grapheme boundary after the byte position `pos`, by [UAX #29](https://www.unicode.org/reports/tr29/): what
a caret and a right arrow move by, never half a character, however many code points it is. From a position inside a
grapheme it goes to that grapheme's end, so a cursor that starts astray is put right. A position at or past the end is
the end.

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

The byte position of the end of the grapheme that holds `pos`; the size of the text when `pos` is at or past its end.

## Complexity

As [grapheme_start](grapheme_start.md)'s, and linear in the grapheme after `pos`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string text = "Zażółć gęślą jaźń — a potem 漢字 i 🇵🇱 na koniec.";
    size_t caret = text.find("🇵🇱");
    println("{} -> {}", caret, txt::grapheme_next(text, caret));  // the flag is one character
    println("{}", txt::grapheme_next(text, caret + 1));
}
```

Output:

```text
48 -> 56
56
```

## See also

- [grapheme_prev](grapheme_prev.md): the boundary before
- [grapheme_start](grapheme_start.md): a position put back on its character's start
- [txt](README.md)
