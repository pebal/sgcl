[sgcl](../README.md) › [io](README.md)

# sgcl::io::color_support

```cpp
#include <sgcl/io/style.h>   // or <sgcl/io.h>

namespace sgcl::io {
    enum class color_support { none, basic, palette, true_color };
}
```

How many colours a stream shows, as [terminal_colors](terminal_colors.md) finds it; what [styled](styled.md) brings a
colour down to.

| Value | Description |
|---|---|
| `none` | none: a file, a pipe, `NO_COLOR`, `TERM=dumb`; a style is plain text |
| `basic` | the 16 colours of the basic palette (SGR 30–37, 90–97) |
| `palette` | the 256 of xterm's palette (`38;5;n`) |
| `true_color` | any colour in 24 bits (`38;2;r;g;b`) |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::color orange = io::color::rgb(255, 135, 0);
    for (io::color_support c : {io::color_support::true_color, io::color_support::palette, io::color_support::basic}) {
        string s = io::styled("x", orange, c);
        println("{}", s.as_string_view().substr(1, s.as_string_view().find('m')));
    }
}
```

Output:

```text
[38;2;255;135;0m
[38;5;208m
[33m
```

## See also

- [terminal_colors](terminal_colors.md)
- [styled](styled.md)
