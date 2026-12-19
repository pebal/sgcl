[sgcl](../../README.md) › [compress](../README.md) › [xz](../xz/README.md) › [writer](README.md)

# sgcl::compress::operator== (sgcl::compress::xz::writer)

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
    compress::xz::writer a(sink);
    compress::xz::writer b = a;
    compress::xz::writer c(sink);
    println("{} {} {}", a == b, a == c, compress::xz::writer() == compress::xz::writer());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](xz-writer.md): a copy that shares the writer
- [sgcl::compress::xz::writer](README.md)
