[sgcl](../../README.md) › [core](../README.md) › [extents](README.md)

# sgcl::operator== (sgcl::extents)

```cpp
template<class OtherIndexType, size_t... OtherExtents>
friend constexpr bool operator==(const extents& a, const extents<OtherIndexType, OtherExtents...>& b) noexcept;
```

Whether two index spaces are the same: the same rank and the same extents, whatever their index types and which of them are static.

## Parameters

| Parameter | Description |
|---|---|
| `a, b` | the index spaces |

## Return value

Whether they are equal.

## Complexity

Linear in the rank.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    println("{} {}", extents<int, 2, 3>() == dextents<long, 2>(2, 3), extents<int, 2>() == extents<int, 2, 1>());
}
```

Output:

```text
true false
```

## See also

- [sgcl::extents\<IndexType, Extents...\>](README.md)
