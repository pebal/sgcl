[sgcl](../../README.md) › [compress](../README.md) › [flate](../flate/README.md) › [reader](README.md)

# sgcl::compress::operator== (sgcl::compress::flate::reader)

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
    io::buffer data(compress::flate::compress("abc"));
    compress::flate::reader a(data);
    compress::flate::reader b = a;
    compress::flate::reader c(data);
    println("{} {} {}", a == b, a == c, compress::flate::reader() == compress::flate::reader());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](flate-reader.md): a copy that shares the reader
- [sgcl::compress::flate::reader](README.md)
