[sgcl](../../README.md) › [compress](../README.md) › [bzip2](../bzip2/README.md) › [reader](README.md)

# sgcl::compress::operator== (sgcl::compress::bzip2::reader)

```cpp
friend bool operator==(const reader& a, const reader& b) noexcept;
```

Whether two handles share one reader: a copy and the reader it was copied from are equal, two readers made by two
constructions are not, even over one stream. Two that hold none are equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the readers compared |

## Return value

`true` when the two hold the same reader, or both none.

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
    io::buffer data(compress::bzip2::compress("abc"));
    compress::bzip2::reader a(data);
    compress::bzip2::reader b = a;
    compress::bzip2::reader c(data);
    println("{} {} {}", a == b, a == c, compress::bzip2::reader() == compress::bzip2::reader());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](bzip2-reader.md): a copy that shares the reader
- [sgcl::compress::bzip2::reader](README.md)
