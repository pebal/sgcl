[sgcl](../../README.md) › [compress](../README.md) › [lz4](../lz4/README.md) › [reader](README.md)

# sgcl::compress::lz4::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader, `true` for one made by a [constructor](lz4-reader.md) and for its copies.

## Parameters

None.

## Return value

`true` when the handle holds a reader.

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
    compress::lz4::reader r;
    println("{}", bool(r));
    io::buffer data(compress::lz4::compress("abc"));
    r = compress::lz4::reader(data);
    println("{}", bool(r));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](lz4-reader.md): a reader that holds none
- [sgcl::compress::lz4::reader](README.md)
