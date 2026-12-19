[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::to_svg

```cpp
string to_svg() const;                                            // (1)
string to_svg(uint32_t border, uint32_t bar_height = 0) const;    // (2)
```

The symbol as an SVG document, one unit a module: a light rectangle and one path of the dark runs of each row (of the bars of a linear symbol), `shape-rendering="crispEdges"` so that a viewer draws no seams.

1. The border the symbology's [quiet_zone](quiet_zone.md), a linear symbol's bars of its nominal height.
2. The border `border` units, the bars `bar_height` units tall (0: the nominal height).

## How it works

The document is built in a room of the managed heap sized at a bound of its length, taken from the symbol's size
before a module is read: the head and the tail, and in each row a dark run at most every other module, each run
`M<x> <y>h<n>v<tall>h-<n>z` at its numbers' most digits. One pass over the modules writes it there, with no counting
pass and no growth. A document that fills half the room or more becomes the string itself, with no copy; one that
fills less, as a symbol of few and wide runs does, is copied once into a string of its exact size, and the room is
freed. A loop of many calls holds more resident memory than one call, the rooms going back to the managed heap:
[qr::to_svg](../qr/to_svg.md) gives the figures measured on large symbols and their loops.

## Parameters

| Parameter | Description |
|---|---|
| `border` | the light margin, in modules |
| `bar_height` | a linear symbol's bars, in modules; 0 for the nominal height |

## Return value

The document, ending with a line feed.

## Complexity

Linear in the modules of the symbol.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string svg = codec::barcode::itf("12")->to_svg(1, 4);
    println("{}", svg);
}
```

Output:

```text
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 29 6" shape-rendering="crispEdges"><path fill="#ffffff" d="M0 0h29v6H0z"/><path fill="#000000" d="M1 1h1v4h-1zM3 1h1v4h-1zM5 1h3v4h-3zM9 1h1v4h-1zM13 1h1v4h-1zM15 1h1v4h-1zM17 1h3v4h-3zM23 1h3v4h-3zM27 1h1v4h-1z"/></svg>

```

## See also

- [to_image](to_image.md)
- [sgcl::codec::barcode](README.md)
