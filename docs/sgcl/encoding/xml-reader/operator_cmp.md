[sgcl](../../README.md) › [encoding](../README.md) › [xml](../xml/README.md) › [reader](README.md)

# sgcl::encoding::operator== (sgcl::encoding::xml::reader)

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
    string doc = "<a/>";
    encoding::xml::reader a(doc);
    encoding::xml::reader b = a;
    encoding::xml::reader c(doc);
    println("{} {} {}", a == b, a == c, encoding::xml::reader() == encoding::xml::reader());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](xml-reader.md): a copy that shares the reader
- [sgcl::encoding::xml::reader](README.md)
