[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::color

```cpp
#include <sgcl/io/style.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class color {
    public:
        enum class kind : uint8_t { none, palette, rgb };
        static const color black, red, green, yellow, blue, magenta, cyan, white;
        static const color bright_black, bright_red, bright_green, bright_yellow,
                           bright_blue, bright_magenta, bright_cyan, bright_white;
    };
}
```

`sgcl::io::color` is a colour of a terminal's text or background, a value of four bytes: the terminal's own colour (the
default constructor), one of the 16 of the basic palette by name (`io::color::red`, `io::color::bright_cyan`), an index
of xterm's 256 ([index](index.md)), or red, green and blue in 24 bits ([rgb](rgb.md)). [styled](../styled.md) writes it
as the terminal can show it ([color_support](../color_support.md)): RGB brought down to the nearest of the palette's
cube or grays on a terminal of 256 colours, and to the nearest of the 16 on a basic one. Compared by value.

## Member types

| Type | Definition |
|---|---|
| [kind](../color-kind.md) | what a colour is: the terminal's own, an index of the palette, RGB |

## Member objects

| Name | Description |
|---|---|
| `black`, `red`, `green`, `yellow`, `blue`, `magenta`, `cyan`, `white` | the palette's 0 to 7 (SGR 30–37) |
| `bright_black` … `bright_white` | the palette's 8 to 15 (SGR 90–97) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](color.md) | the terminal's own colour |
| [index](index.md) | a colour of xterm's palette by its index |
| [rgb](rgb.md) | a colour in 24 bits |
| [type](type.md) | what the colour is |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | compares two colours |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::style alert = {.foreground = io::color::bright_white, .background = io::color::red, .bold = true};
    println("{}", io::styled("FAILED", alert, io::color_support::basic).replace("\x1b", "^["));
}
```

Output:

```text
^[[1;97;41mFAILED^[[0m
```

## See also

- [style](../style.md): a colour of the text and of its background, the attributes
- [styled](../styled.md), [terminal_colors](../terminal_colors.md)
