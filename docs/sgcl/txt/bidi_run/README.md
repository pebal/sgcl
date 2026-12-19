[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::bidi_run

```cpp
#include <sgcl/txt/bidi.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct bidi_run {
        string_slice text;
        uint8_t level = 0;
        bool right_to_left() const noexcept;
    };

    class bidi_runs {
    public:
        using run = bidi_run;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`txt::bidi_run` is one piece of [bidi_runs](../bidi_runs/README.md), the element type of that range, which names it
`run` as well: a run of code points next to each other in the text and at one level, which a renderer draws as
one. The text is in the order it is stored; a piece of odd level has its characters drawn in reverse. It stands at
the scope of the module so that the range can name its element type before its own body.

## Rules

- An aggregate.

## Member objects

| Member | Description |
|---|---|
| `text` | the bytes of the piece, a slice of the text the range was made from |
| `level` | the embedding level the piece runs at: even left to right, odd right to left; 0 by default |

## Member functions

| Function | Description |
|---|---|
| [right_to_left](right_to_left.md) | checks whether the piece runs right to left |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    for (txt::bidi_run piece : txt::bidi_runs("abc אבג")) {
        println("[{}] at {}, {} bytes", piece.text, piece.level, piece.text.size());
    }
}
```

Output:

```text
[abc ] at 0, 4 bytes
[אבג] at 1, 6 bytes
```

## See also

- [bidi_runs](../bidi_runs/README.md): the pieces in the order they are drawn
- [mirrored](../mirrored.md): the glyphs a right to left piece changes
