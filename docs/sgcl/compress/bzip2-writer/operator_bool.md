[sgcl](../../README.md) › [compress](../README.md) › [bzip2](../bzip2/README.md) › [writer](README.md)

# sgcl::compress::bzip2::writer::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a writer: `false` for a default-constructed writer, `true` for one made by a [constructor](bzip2-writer.md) and for its copies.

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
    compress::bzip2::writer w;
    println("{}", bool(w));
    io::buffer sink;
    w = compress::bzip2::writer(sink);
    println("{}", bool(w));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](bzip2-writer.md): a writer that holds none
- [sgcl::compress::bzip2::writer](README.md)
