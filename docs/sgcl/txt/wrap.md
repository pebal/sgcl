[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::wrap

```cpp
#include <sgcl/txt/segment.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    vector<string_slice> wrap(const string& text, size_t width) noexcept;          // (1)
    vector<string_slice> wrap(const string_slice& text, size_t width) noexcept;    // (2)
}
```

Returns the text laid into lines no wider than `width` **columns** ([columns](columns.md): terminal cells, not bytes
and not code points), cut only where [UAX #14](https://www.unicode.org/reports/tr14/) allows a line to be broken
([line_breaks](line_breaks/README.md)) and at the hard breaks the text already has. What a monospaced renderer and a table of
columns need.

A line is a slice of the text with its trailing spaces dropped, so no line is copied. A piece wider than the limit on
its own takes a line of its own and overflows it, because the alternative is cutting a word in half. A run of Thai,
Lao, Khmer or Burmese is such a piece unless the program includes the language's
[dictionary](dictionaries.md), which lets [line_breaks](line_breaks/README.md) break it between its words.

1. The text is a [string](../core/string/README.md), taken whole as a slice of itself and laid out as (2) lays it
   out: the same object, nothing copied. A literal, a pointer up to its NUL, a `std::string` or a text with only an
   `as_string()` comes here as a string made once at the call, which the lines hold; a `std::string_view` comes as
   the copy the call spells, `string(view)`.
2. The text is a [slice](../core/slice/README.md), a string or a piece of one, and the lines hold it: they are slices
   of its object, nothing copied.

- (1–2) A text of [family::text](../core/family/text.md) with an `as_slice()` of its own converts to both and makes
  the call ambiguous: it is written `txt::wrap(x.as_slice(), width)`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |
| `width` | the most columns a line may take |

## Return value

The lines, in order, each a slice of the text without its trailing spaces and its line break.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string text = "Zażółć gęślą jaźń — a potem 漢字 i 🇵🇱 na koniec.";
    for (auto line : txt::wrap(text, 24)) {
        print("|{}", line);
        for (int i : range(24 - txt::columns(line))) {
            print(" ");
        }
        println("|");
    }
}
```

Output:

```text
|Zażółć gęślą jaźń — a   |
|potem 漢字 i 🇵🇱 na      |
|koniec.                 |
```

## See also

- [line_breaks](line_breaks/README.md): where a line may be broken
- [truncate](truncate.md): a text cut to a width
- [columns](columns.md): the cells a text takes
- [txt](README.md)
