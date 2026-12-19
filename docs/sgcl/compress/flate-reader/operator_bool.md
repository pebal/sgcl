[sgcl](../../README.md) › [compress](../README.md) › [flate](../flate/README.md) › [reader](README.md)

# sgcl::compress::flate::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader, `true` for one made by a [constructor](flate-reader.md) and for its copies.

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
    compress::flate::reader r;
    println("{}", bool(r));
    io::buffer data(compress::flate::compress("abc"));
    r = compress::flate::reader(data);
    println("{}", bool(r));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](flate-reader.md): a reader that holds none
- [sgcl::compress::flate::reader](README.md)
