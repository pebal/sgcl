[sgcl](../../README.md) › [compress](../README.md) › [lzma](../lzma/README.md) › [reader](README.md)

# sgcl::compress::lzma::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader, `true` for one made by a [constructor](lzma-reader.md) and for its copies.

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
    compress::lzma::reader r;
    println("{}", bool(r));
    io::buffer data(compress::lzma::compress("abc"));
    r = compress::lzma::reader(data);
    println("{}", bool(r));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](lzma-reader.md): a reader that holds none
- [sgcl::compress::lzma::reader](README.md)
