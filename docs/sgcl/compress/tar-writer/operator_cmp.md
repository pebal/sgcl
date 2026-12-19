[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [writer](README.md)

# sgcl::compress::tar::operator== (sgcl::compress::tar::writer)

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
    compress::tar::writer a(sink);
    compress::tar::writer b = a;
    compress::tar::writer c(sink);
    println("{} {} {}", a == b, a == c, compress::tar::writer() == compress::tar::writer());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](tar-writer.md): a copy that shares the writer
- [sgcl::compress::tar::writer](README.md)
