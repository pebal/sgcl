[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::grapheme_prev

```cpp
#include <sgcl/txt/segment.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    size_t grapheme_prev(string_view text, size_t pos) noexcept;
}
```

Returns the last grapheme boundary before the byte position `pos`, by [UAX
#29](https://www.unicode.org/reports/tr29/): what a left arrow and a backspace move by, never half a character,
however many code points it is. From a position inside a grapheme it goes to that grapheme's start, so a cursor that
starts astray is put right. A position past the end is taken as the end; the boundary before 0 is 0.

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

The byte position of the boundary before `pos`; 0 when `pos` is 0.

## Complexity

As [grapheme_start](grapheme_start.md)'s at `pos - 1`: constant for text of practice, linear in the cluster before
`pos` and in a run of regional indicators.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string s = "ae\u0301\U0001F1F5\U0001F1F1";  // a, e and an acute, a flag
    size_t caret = s.size();
    while (caret > 0) {
        caret = txt::grapheme_prev(s, caret);  // a backspace
        print("{} ", caret);
    }
    println();
    println("{} {}", txt::grapheme_prev(s, 2), txt::grapheme_prev(s, 0));
}
```

Output:

```text
4 1 0 
1 0
```

## See also

- [grapheme_next](grapheme_next.md): the boundary after
- [grapheme_start](grapheme_start.md): a position put back on its character's start
- [txt](README.md)
