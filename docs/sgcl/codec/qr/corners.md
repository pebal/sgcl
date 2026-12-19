[sgcl](../../README.md) › [codec](../README.md) › [qr](README.md)

# sgcl::codec::qr::corners

```cpp
array<math::point, 4> corners() const noexcept;
```

Where the symbol is: the outer corners of its modules — top left, top right, bottom right and bottom left of the
symbol as written, so that a symbol turned or mirrored gives its corners turned or mirrored with it — in the image's
pixels, the centre of pixel (x, y) at (x + 0.5, y + 0.5). Of a symbol made, not read, the corners in modules:
(0, 0), ([size](size.md), 0), (size, size), (0, size), the coordinates [dark](dark.md) takes.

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
    codec::qr made = codec::qr::encode("SGCL");
    for (auto p : made.corners()) {
        print("{:.0f},{:.0f} ", p.x, p.y);
    }
    println("");
    codec::qr back = codec::qr::read(made.to_image(4));
    for (auto p : back.corners()) {
        print("{:.0f},{:.0f} ", p.x, p.y);
    }
    println("");
}
```

Output:

```text
0,0 21,0 21,21 0,21 
16,16 100,16 100,100 16,100 
```

## See also

- [read](read.md), [read_all](read_all.md)
- [sgcl::codec::qr](README.md)
