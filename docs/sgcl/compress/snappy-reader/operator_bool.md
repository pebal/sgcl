[sgcl](../../README.md) › [compress](../README.md) › [snappy](../snappy/README.md) › [reader](README.md)

# sgcl::compress::snappy::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader, `true` for one made by a [constructor](snappy-reader.md) and for its copies.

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
    compress::snappy::reader r;
    println("{}", bool(r));
    io::buffer data(compress::snappy::compress("abc"));
    r = compress::snappy::reader(data);
    println("{}", bool(r));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](snappy-reader.md): a reader that holds none
- [sgcl::compress::snappy::reader](README.md)
