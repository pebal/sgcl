[sgcl](../../README.md) › [core](../README.md) › [runes](../runes/README.md)

# sgcl::runes::iterator

```cpp
#include <sgcl/core/slice.h>   // or <sgcl/core.h>

namespace sgcl {
    class runes {
    public:
        class iterator;
    };
}
```

`sgcl::runes::iterator` is the bidirectional iterator of [runes](../runes/README.md), and what `begin<char32_t>()` of
a [string](../string/begin.md) or a text [slice](../slice/begin.md) returns: its `*` is the code point at its
position, decoded when the iterator reaches it, forwards by `++` and backwards by `--`, and it knows that
position in bytes and the bytes the code point takes. The two
are what Go's `for i, r := range s` gives beside the rune: the way back from a code point to the bytes of the text,
for a slice of it, a search from it, or a position to report.

## Rules

- An iterator holds a view of the text and a position in it, not the range: it is valid while the text's object
  lives, which the range, the string and every slice of it keep.
- `*` returns the code point by value, `char32_t`: there is no element in memory to refer to.
- Two iterators are equal when they are at the same byte position.
- `--` steps back one code point: it reads back up to four bytes for the start of the sequence that ends before
  the position and decodes it forwards ([utf8::decode_last](../utf8/decode_last.md)). The backward decoding agrees
  with the forward one on the width of every byte — one byte for a byte that is not the end of a valid sequence —
  so `--(++it) == it` on any bytes, valid or not, and a walk back visits exactly the code points of the walk
  forwards, at the same positions. `--` at `begin()` is undefined, as with `std`.

## Member types

| Type | Definition |
|---|---|
| `iterator_concept` | `std::bidirectional_iterator_tag` |
| `iterator_category` | `std::bidirectional_iterator_tag` |
| `value_type` | `char32_t` |
| `difference_type` | `ptrdiff_t` |
| `reference` | `char32_t` |
| `pointer` | `void` |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the default iterator, at no text; an iterator of a text is made by [begin](../runes/begin.md) and [end](../runes/end.md) |
| `operator*` | the code point at the position, `char32_t`; `utf8::replacement` for an invalid byte |
| `operator++` | moves past the code point, by its width in bytes |
| `operator--` | moves back to the code point before, by its width in bytes |
| `operator==` | checks whether two iterators are at the same byte position |

#### Observers

| Function | Description |
|---|---|
| [pos](pos.md) | the byte position of the code point in the text |
| [width](width.md) | the bytes the code point takes |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string s = "zażółć gęślą jaźń";
    vector<string_slice> marked;
    for (auto it = s.runes().begin(); it != s.runes().end(); ++it) {
        if (*it > 0x7F) {
            marked.push_back(s.as_slice(it.pos(), it.width()));  // the bytes of the letter
        }
    }
    println("{}", marked);
}
```

Output:

```text
["ż", "ó", "ł", "ć", "ę", "ś", "ą", "ź", "ń"]
```

## See also

- [utf8::decode](../utf8/decode.md), [utf8::decode_last](../utf8/decode_last.md): what a step does, forwards and backwards
- [sgcl::runes](../runes/README.md)
