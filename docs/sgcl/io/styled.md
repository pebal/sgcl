[sgcl](../README.md) › [io](README.md)

# sgcl::io::styled

```cpp
#include <sgcl/io/style.h>   // or <sgcl/io.h>

namespace sgcl::io {
    string styled(const string& text, const style& s,                     // (1)
                  color_support support = terminal_colors()) noexcept;
    string styled(const string& text, const color& c,                     // (2)
                  color_support support = terminal_colors()) noexcept;
}
```

Returns the text in the style, for a terminal: the SGR sequence that turns the style on, the text, `ESC[0m` after it. A
colour the terminal cannot show is brought down to the nearest it can (true colour to xterm's 256, those to the 16 basic
ones, by distance in RGB). Where the stream shows no colour, or the style is plain, the text as it is: a program styles
its output unconditionally and a file or a pipe gets plain text. The support by default is standard output's, asked at
each call.

1. In a [style](style.md).
2. In a colour, the one-line form of `styled(text, {.foreground = c})`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text |
| `s` | the style |
| `c` | the colour of the characters |
| `support` | what the stream shows; standard output's by default |

## Return value

The text with its sequences, or as it is.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::styled("passed", io::color::green, io::color_support::basic).replace("\x1b", "^["));
    println("{}", io::styled("plain", io::color::green, io::color_support::none));
}
```

Output:

```text
^[[32mpassed^[[0m
plain
```

## See also

- [style](style.md), [color](color/README.md)
- [terminal_colors](terminal_colors.md)
