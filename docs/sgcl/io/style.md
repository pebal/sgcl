[sgcl](../README.md) › [io](README.md)

# sgcl::io::style

```cpp
#include <sgcl/io/style.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct style {
        color foreground;
        color background;
        bool bold = false;
        bool dim = false;
        bool italic = false;
        bool underline = false;
        bool blink = false;
        bool reverse = false;
        bool strikethrough = false;

        friend constexpr bool operator==(const style&, const style&) noexcept = default;
    };
}
```

`sgcl::io::style` is how [styled](styled.md) shows a text: its colour and its background's ([color](color/README.md)),
and the attributes of ECMA-48's SGR. The default is plain text. Compared field by field.

## Member objects

| Field | Description |
|---|---|
| `foreground` | the colour of the characters; the terminal's own by default |
| `background` | the colour behind them; the terminal's own by default |
| `bold` | SGR 1 |
| `dim` | SGR 2, fainter |
| `italic` | SGR 3 |
| `underline` | SGR 4 |
| `blink` | SGR 5 |
| `reverse` | SGR 7, the two colours swapped |
| `strikethrough` | SGR 9 |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::style warning = {.foreground = io::color::yellow, .bold = true};
    println("{}", io::styled("careful", warning, io::color_support::basic).replace("\x1b", "^["));
}
```

Output:

```text
^[[1;33mcareful^[[0m
```

## See also

- [styled](styled.md)
- [color](color/README.md)
