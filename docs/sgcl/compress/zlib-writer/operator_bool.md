[sgcl](../../README.md) › [compress](../README.md) › [zlib](../zlib/README.md) › [writer](README.md)

# sgcl::compress::zlib::writer::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a writer: `false` for a default-constructed writer, `true` for one made by a [constructor](zlib-writer.md) and for its copies.

## Parameters

None.

## Return value

`true` when the handle holds a writer.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    compress::zlib::writer w;
    println("{}", bool(w));
    io::buffer sink;
    w = compress::zlib::writer(sink);
    println("{}", bool(w));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](zlib-writer.md): a writer that holds none
- [sgcl::compress::zlib::writer](README.md)
