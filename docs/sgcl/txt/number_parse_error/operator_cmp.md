[sgcl](../../README.md) › [txt](../README.md) › [number_parse_error](README.md)

# sgcl::txt::operator==, operator!= (sgcl::txt::number_parse_error)

```cpp
friend bool operator==(const number_parse_error& a, const number_parse_error& b) noexcept;
```

Whether the two errors have the same sentence at the same byte. `!=` is the negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the errors |

## Return value

`true` when the sentences and the offsets are the same.

## Complexity

Linear in the length of the sentences.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto a = txt::parse_number("x", txt::locale("pl"));
    auto b = txt::parse_number("y", txt::locale("pl"));
    println(a.error() == b.error());
}
```

Output:

```text
true
```

## See also

- [sgcl::txt::number_parse_error](README.md)
