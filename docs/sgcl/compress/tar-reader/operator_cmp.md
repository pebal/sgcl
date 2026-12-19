[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [reader](README.md)

# sgcl::compress::tar::operator== (sgcl::compress::tar::reader)

```cpp
friend bool operator==(const reader& a, const reader& b) noexcept;
```

Whether two handles share one reader: a copy and the reader it was copied from are equal, two readers made by two
constructions are not, even over one archive. Two that hold none are equal. `!=` is made from it by the compiler.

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
    io::buffer archive;  // an empty archive: nothing is read yet
    compress::tar::reader a(archive);
    compress::tar::reader b = a;
    compress::tar::reader c(archive);
    println("{} {} {}", a == b, a == c, compress::tar::reader() == compress::tar::reader());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](tar-reader.md): a copy that shares the reader
- [sgcl::compress::tar::reader](README.md)
