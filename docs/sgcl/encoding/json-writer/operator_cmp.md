[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [writer](README.md)

# sgcl::encoding::operator== (sgcl::encoding::json::writer)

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
    encoding::json::writer a(out);
    encoding::json::writer b = a;
    encoding::json::writer c(out);
    println("{} {} {}", a == b, a == c, encoding::json::writer() == encoding::json::writer());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](json-writer.md): a copy that shares the writer
- [sgcl::encoding::json::writer](README.md)
