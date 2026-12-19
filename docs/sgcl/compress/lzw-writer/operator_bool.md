[sgcl](../../README.md) › [compress](../README.md) › [lzw](../lzw/README.md) › [writer](README.md)

# sgcl::compress::lzw::writer::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a writer: `false` for a default-constructed writer, `true` for one made by a [constructor](lzw-writer.md) and for its copies.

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
    compress::lzw::writer w;
    println("{}", bool(w));
    io::buffer sink;
    w = compress::lzw::writer(sink, compress::lzw::order::lsb, 8);
    println("{}", bool(w));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](lzw-writer.md): a writer that holds none
- [sgcl::compress::lzw::writer](README.md)
