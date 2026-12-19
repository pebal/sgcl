[sgcl](../../README.md) › [txt](../README.md) › [bidi_runs](README.md)

# sgcl::txt::bidi_runs::bidi_runs

```cpp
bidi_runs() noexcept = default;                                                                       // (1)
explicit bidi_runs(const string& text, direction paragraph = direction::automatic) noexcept;          // (2)
explicit bidi_runs(const string_slice& text, direction paragraph = direction::automatic) noexcept;    // (3)
```

Constructs the pieces of a text in the order they are drawn: the bidirectional algorithm of
[UAX #9](https://www.unicode.org/reports/tr9/) is run over the whole text, a paragraph at a time (rule P1), and the
pieces are cut and held. `txt::bidi_runs(s)` looks like a call and is a construction, as [runes](../../core/runes/README.md) is.

1. No pieces, over no text.
2. The pieces of a text that is a [string](../../core/string/README.md), taken whole as a slice of itself and held as
   (3) holds it: the same object, nothing copied. A literal, a pointer up to its NUL, a `std::string` or a text with
   only an `as_string()` comes here as a string made once at the call, which the range holds; a `std::string_view`
   comes as the copy the call spells, `string(view)`.
3. The pieces of a text, which the range holds: a slice of a string or a piece of one, and with it the object the
   bytes lie in, nothing copied.

- (2–3) The direction of every paragraph is `paragraph`, or its first strong character's when it is
  `direction::automatic` ([direction](../direction.md)). An invalid byte of UTF-8 is one code point, `U+FFFD`. A
  text of [family::text](../../core/family/text.md) with an `as_slice()` of its own converts to both and makes the
  call ambiguous: it is written `txt::bidi_runs(x.as_slice())`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |
| `paragraph` | the direction of every paragraph, or `direction::automatic` for each to decide |

## Complexity

Linear in the length of the text times the number of levels it reaches, two or three in a real text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::bidi_runs none;
    println("{}", none.empty());

    string line = "Nazwa: שלום abc";
    txt::bidi_runs automatic(line.as_slice(7));
    txt::bidi_runs ltr(line.as_slice(7), txt::direction::left_to_right);
    for (auto& runs : {automatic, ltr}) {
        for (auto piece : runs) {
            print("[{}] {}  ", piece.text, piece.level);
        }
        println();
    }
}
```

Output:

```text
true
[abc] 2  [שלום ] 1  
[שלום] 1  [ abc] 0  
```

## See also

- [paragraph](paragraph.md): the direction the paragraph resolved to
- [text](text.md): the slice the pieces are cut from
- [sgcl::txt::bidi_runs](README.md)
