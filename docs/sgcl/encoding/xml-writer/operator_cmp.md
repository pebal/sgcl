[sgcl](../../README.md) › [encoding](../README.md) › [xml](../xml/README.md) › [writer](README.md)

# sgcl::encoding::operator== (sgcl::encoding::xml::writer)

```cpp
friend bool operator==(const writer& a, const writer& b) noexcept;
```

Whether two handles are one writer: a copy and the writer it was copied from are equal, two writers made by two
constructors are not, even over one stream. Two empty ones are equal. `!=` is made from it by the compiler.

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
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer out;
    encoding::xml::writer a(out);
    encoding::xml::writer b = a;
    encoding::xml::writer c(out);
    println("{} {} {}", a == b, a == c, encoding::xml::writer() == encoding::xml::writer());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](xml-writer.md): a copy that shares the writer
- [sgcl::encoding::xml::writer](README.md)
