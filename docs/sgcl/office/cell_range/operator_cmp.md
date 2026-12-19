[sgcl](../../README.md) › [office](../README.md) › [cell_range](README.md)

# sgcl::office::operator== (sgcl::office::cell_range)

```cpp
friend bool operator==(const cell_range&, const cell_range&) = default;
```

Whether the two ranges have the same four bounds. `!=` is made from it by the compiler.

## Parameters

None.

## Return value

`true` when they are equal.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    auto a = office::cell_range::parse("D9:B2").value();
    println(a == office::cell_range::parse("B2:D9").value());
}
```

Output:

```text
true
```

## See also

- [sgcl::office::cell_range](README.md)
