[sgcl](../../README.md) › [compress](../README.md) › [lzw](../lzw/README.md) › [reader](README.md)

# sgcl::compress::operator== (sgcl::compress::lzw::reader)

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
    io::buffer data(compress::lzw::compress(string("abc").as_span(), compress::lzw::order::lsb, 8));
    compress::lzw::reader a(data, compress::lzw::order::lsb, 8);
    compress::lzw::reader b = a;
    compress::lzw::reader c(data, compress::lzw::order::lsb, 8);
    println("{} {} {}", a == b, a == c, compress::lzw::reader() == compress::lzw::reader());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](lzw-reader.md): a copy that shares the reader
- [sgcl::compress::lzw::reader](README.md)
