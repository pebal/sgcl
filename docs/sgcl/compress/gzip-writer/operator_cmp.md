[sgcl](../../README.md) › [compress](../README.md) › [gzip](../gzip/README.md) › [writer](README.md)

# sgcl::compress::operator== (sgcl::compress::gzip::writer)

```cpp
friend bool operator==(const writer& a, const writer& b) noexcept;
```

Whether two handles share one writer: a copy and the writer it was copied from are equal, two writers made by two
constructions are not, even over one stream. Two that hold none are equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the writers compared |

## Return value

`true` when the two hold the same writer, or both none.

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
    io::buffer sink;
    compress::gzip::writer a(sink);
    compress::gzip::writer b = a;
    compress::gzip::writer c(sink);
    println("{} {} {}", a == b, a == c, compress::gzip::writer() == compress::gzip::writer());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](gzip-writer.md): a copy that shares the writer
- [sgcl::compress::gzip::writer](README.md)
