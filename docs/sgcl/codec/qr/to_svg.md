[sgcl](../../README.md) › [codec](../README.md) › [qr](README.md)

# sgcl::codec::qr::to_svg

```cpp
string to_svg(uint32_t border = 4) const;
```

The symbol as an SVG document: a light square of `size() + 2 · border` units and one path of the dark modules,
each row's run of them a rectangle, one unit a module, `shape-rendering="crispEdges"` so that a viewer draws no
seams. It scales to any size without blur.

## How it works

The document is built in a room of the managed heap sized at a bound of its length, taken from the symbol's size
before a module is read: the head and the tail, and in each row a dark run at most every other module, each run
`M<x> <y>h<n>v1h-<n>z` at its numbers' most digits. One pass over the modules writes it there, with no counting pass
and no growth. A document that fills half the room or more becomes the string itself, with no copy; one that fills
less is copied once into a string of its exact size, and the room is freed. A version 40 symbol is the second case:
its 119 831 bytes take less than half of a room of 315 KB, since a QR code's dark runs are far fewer than one every
other module.

Measured on version 40 symbols under load: 0.23 to 0.32 ms a call. One call peaks at 7.7 MB of resident memory, as a
`std::string` grown by appends does. In a loop the peak depends on the loop. A program that encodes a version 40
symbol of 2300 capitals once and draws it n times peaked at 18.1 MB for 400 calls, 26.7 MB for 4000 and 26.9 MB for
16 000, against 10.8, 12.9 and 15.7 MB for such a string; one that draws a version 40 symbol of 2953 bytes at level L
4000 and 16 000 times after a first call peaked at 15.3 to 17.4 MB, against 10.7 to 12.8 MB. The rooms freed go back
to the managed heap, which keeps them for reuse, where the string's growth went back to `malloc`.

## Parameters

| Parameter | Description |
|---|---|
| `border` | the quiet zone in modules; 4 unless told |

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
    string svg = codec::qr::encode("SGCL")->to_svg();
    println("{}", svg.substr(0, svg.find('>') + 1));  // the root element's tag
    println("{} bytes", svg.size());
}
```

Output:

```text
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 29 29" shape-rendering="crispEdges">
1702 bytes
```

## See also

- [to_image](to_image.md): the symbol as an image
- [sgcl::codec::qr](README.md)
