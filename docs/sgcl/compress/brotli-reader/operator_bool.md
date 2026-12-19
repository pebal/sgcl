[sgcl](../../README.md) › [compress](../README.md) › [brotli](../brotli/README.md) › [reader](README.md)

# sgcl::compress::brotli::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader, `true` for one made by a [constructor](brotli-reader.md) and for its copies.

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
    compress::brotli::reader r;
    println("{}", bool(r));
    io::buffer data(compress::brotli::compress("abc"));
    r = compress::brotli::reader(data);
    println("{}", bool(r));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](brotli-reader.md): a reader that holds none
- [sgcl::compress::brotli::reader](README.md)
