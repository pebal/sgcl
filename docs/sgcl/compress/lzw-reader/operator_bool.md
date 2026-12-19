[sgcl](../../README.md) › [compress](../README.md) › [lzw](../lzw/README.md) › [reader](README.md)

# sgcl::compress::lzw::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader, `true` for one made by a [constructor](lzw-reader.md) and for its copies.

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
    compress::lzw::reader r;
    println("{}", bool(r));
    io::buffer data(compress::lzw::compress(string("abc").as_span(), compress::lzw::order::lsb, 8));
    r = compress::lzw::reader(data, compress::lzw::order::lsb, 8);
    println("{}", bool(r));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](lzw-reader.md): a reader that holds none
- [sgcl::compress::lzw::reader](README.md)
