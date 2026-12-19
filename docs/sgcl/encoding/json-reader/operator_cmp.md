[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [reader](README.md)

# sgcl::encoding::operator== (sgcl::encoding::json::reader)

```cpp
friend bool operator==(const reader& a, const reader& b) noexcept;
```

Whether two handles are one reader: a copy and the reader it was copied from are equal, two readers made by two
constructors are not, even of one text. Two empty ones are equal. `!=` is made from it by the compiler.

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
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = "[1]";
    encoding::json::reader a(text);
    encoding::json::reader b = a;
    encoding::json::reader c(text);
    println("{} {} {}", a == b, a == c, encoding::json::reader() == encoding::json::reader());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](json-reader.md): a copy that shares the reader
- [sgcl::encoding::json::reader](README.md)
