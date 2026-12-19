[sgcl](../../README.md) › [txt](../README.md) › [word_breaks](README.md)

# sgcl::txt::word_breaks::word_breaks

```cpp
word_breaks() noexcept = default;                           // (1)
explicit word_breaks(const string& text) noexcept;          // (2)
explicit word_breaks(const string_slice& text) noexcept;    // (3)
```

Constructs the range of the text cut at every word boundary. `txt::word_breaks(s)` looks like a call and is a
construction, as [runes](../../core/runes/README.md) is. Nothing is found until the walk.

1. An empty range, over no text.
2. The segments of a text that is a [string](../../core/string/README.md), taken whole as a slice of itself and held
   as (3) holds it: the same object, nothing copied. A literal, a pointer up to its NUL, a `std::string` or a text
   with only an `as_string()` comes here as a string made once at the call, which the range holds; a
   `std::string_view` comes as the copy the call spells, `string(view)`.
3. The segments of a text, which the range holds: a slice of a string or a piece of one, and with it the object the
   bytes lie in, nothing copied.

- (2–3) A range made of a temporary text may be walked after the statement that made it. A text of
  [family::text](../../core/family/text.md) with an `as_slice()` of its own converts to both and makes the call
  ambiguous: it is written `txt::word_breaks(x.as_slice())`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::word_breaks none;
    println("{}", none.empty());

    string line = "key=3.14 e-mail";
    for (auto w : txt::word_breaks(line.as_slice(4))) {
        print("[{}]", w);
    }
    println();
}
```

Output:

```text
true
[3.14][ ][e][-][mail]
```

## See also

- [text](text.md): the slice the range walks
- [sgcl::txt::word_breaks](README.md)
