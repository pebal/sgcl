[sgcl](../../README.md) › [compress](../README.md) › [zstd](../zstd/README.md) › [reader](README.md)

# sgcl::compress::zstd::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader, `true` for one made by a [constructor](zstd-reader.md) and for its copies.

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
    compress::zstd::reader r;
    println("{}", bool(r));
    io::buffer data(compress::zstd::compress("abc"));
    r = compress::zstd::reader(data);
    println("{}", bool(r));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](zstd-reader.md): a reader that holds none
- [sgcl::compress::zstd::reader](README.md)
