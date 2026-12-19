[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md) › [writer](README.md)

# sgcl::compress::zip::operator== (sgcl::compress::zip::writer)

```cpp
friend bool operator==(const writer& a, const writer& b) noexcept;
```

Whether two handles share one writer: a copy and the writer it was copied from are equal, two writers made by two
constructions are not, even over one archive. Two that hold none are equal. `!=` is made from it by the compiler.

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
    compress::zip::writer a(sink);
    compress::zip::writer b = a;
    compress::zip::writer c(sink);
    println("{} {} {}", a == b, a == c, compress::zip::writer() == compress::zip::writer());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](zip-writer.md): a copy that shares the writer
- [sgcl::compress::zip::writer](README.md)
