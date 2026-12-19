[sgcl](../../README.md) › [compress](../README.md) › [xz](../xz/README.md) › [reader](README.md)

# sgcl::compress::xz::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader, `true` for one made by a [constructor](xz-reader.md) and for its copies.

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
    compress::xz::reader r;
    println("{}", bool(r));
    io::buffer data(compress::xz::compress("abc"));
    r = compress::xz::reader(data);
    println("{}", bool(r));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](xz-reader.md): a reader that holds none
- [sgcl::compress::xz::reader](README.md)
