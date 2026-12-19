[sgcl](../README.md) › [io](README.md)

# sgcl::io::terminal_colors

```cpp
#include <sgcl/io/style.h>   // or <sgcl/io.h>

namespace sgcl::io {
    color_support terminal_colors(int fd = 1) noexcept;
}
```

Returns how many colours the stream on the descriptor shows ([color_support](color_support.md)), standard output by
default, from whether it is a terminal and from the environment, in this order: `NO_COLOR` set and not empty
(no-color.org) is none, whatever else; `FORCE_COLOR` (`0` or `false` none, `1` basic, `2` 256, `3` 24 bits, each the
level it names whatever `TERM` and `COLORTERM` say; another value, `true` among them, what they say) and
`CLICOLOR_FORCE` (not `0`) give colour to a stream that is no terminal (a pipe into `less -R`, a CI log); a stream that
is no terminal otherwise none; a terminal with `TERM=dumb`, or with no `TERM`, none; `COLORTERM=truecolor` or `24bit`,
or a `TERM` naming `-direct`, 24 bits; a `TERM` naming `256color` the palette; any other terminal the 16 basic colours.
On Windows a console has its virtual terminal processing turned on here, as it must be for it to read the sequences. A
program that writes much asks once and gives the answer to [styled](styled.md).

## Parameters

| Parameter | Description |
|---|---|
| `fd` | the descriptor; 1 by default |

## Return value

The colours the stream shows.

## Complexity

Constant: an `isatty` and a few variables read.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::color_support colors = io::terminal_colors();
    println("{}", io::styled("ok", io::color::green, colors));
}
```

## See also

- [styled](styled.md)
- [is_terminal](is_terminal.md)
