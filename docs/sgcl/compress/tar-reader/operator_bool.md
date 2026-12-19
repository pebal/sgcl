[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [reader](README.md)

# sgcl::compress::tar::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader, `true` for one made by a [constructor](tar-reader.md) and for its copies.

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
    compress::tar::reader r;
    println("{}", bool(r));
    io::buffer archive;  // an empty archive: nothing is read yet
    r = compress::tar::reader(archive);
    println("{}", bool(r));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](tar-reader.md): a reader that holds none
- [sgcl::compress::tar::reader](README.md)
