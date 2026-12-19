[sgcl](../../README.md) › [encoding](../README.md) › [mime](README.md)

# sgcl::encoding::mime::type, subtype, essence

```cpp
string type() const noexcept;       // (1)
string subtype() const noexcept;    // (2)
string essence() const noexcept;    // (3)
```

1. The type, `text`, lower-cased.
2. The subtype, `html`, lower-cased.
3. Both, `text/html`: what WHATWG names the essence of a MIME type.

## Parameters

None.

## Return value

The text; empty for the empty type.

## Complexity

Linear in the size of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::mime type("Image/SVG+XML; charset=utf-8");
    println("{} {} {}", type.type(), type.subtype(), type.essence());
}
```

Output:

```text
image svg+xml image/svg+xml
```

## See also

- [essence_of](essence_of.md)
- [sgcl::encoding::mime](README.md)
