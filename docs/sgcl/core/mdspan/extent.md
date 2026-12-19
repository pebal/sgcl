[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::extent

```cpp
constexpr index_type extent(rank_type r) const noexcept;
```

The extent of dimension `r` (below `rank()`).

## Parameters

| Parameter | Description |
|---|---|
| `r` | the rank index |

## Return value

The extent.

## Complexity

Constant.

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
    int a[6] = {};
    mdspan<int, dims<2>> m(a, 2, 3);
    println("{}x{}", m.extent(0), m.extent(1));
}
```

Output:

```text
2x3
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
