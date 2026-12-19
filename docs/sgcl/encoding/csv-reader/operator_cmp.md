[sgcl](../../README.md) › [encoding](../README.md) › [csv](../csv/README.md) › [reader](README.md)

# sgcl::encoding::operator== (sgcl::encoding::csv::reader)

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
    string text = "a,b\n";
    encoding::csv::reader a(text);
    encoding::csv::reader b = a;
    encoding::csv::reader c(text);
    println("{} {} {}", a == b, a == c, encoding::csv::reader() == encoding::csv::reader());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](csv-reader.md): a copy that shares the reader
- [sgcl::encoding::csv::reader](README.md)
