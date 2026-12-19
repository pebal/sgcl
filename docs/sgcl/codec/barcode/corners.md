[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::corners

```cpp
array<math::point, 4> corners() const noexcept;
```

Where the symbol is, in the image's pixels (the centre of pixel (x, y) at (x + 0.5, y + 0.5)): a 2D symbol's outer
corners, top left, top right, bottom right and bottom left as written, turned with it; a linear symbol's the
quadrilateral of the lines across it that read it, from the first bar to the last (the bars' full height is not
measured). Of a symbol made, not read, the corners in modules: (0, 0), ([width](width.md), 0), (width,
[height](height.md)), (0, height).

## Parameters

None.

## Return value

The four corners, [math::point](../../math/point.md)s.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode made = codec::barcode::datamatrix("SGCL");
    for (auto p : made.corners()) {
        print("{:.0f},{:.0f} ", p.x, p.y);
    }
    println("");
    codec::barcode back = codec::barcode::read(made.to_image(4));
    for (auto p : back.corners()) {
        print("{:.0f},{:.0f} ", p.x, p.y);
    }
    println("");
}
```

Output:

```text
0,0 12,0 12,12 0,12 
4,4 52,4 52,52 4,52 
```

## See also

- [read](read.md), [read_all](read_all.md)
- [sgcl::codec::barcode](README.md)
