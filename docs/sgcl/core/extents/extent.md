[sgcl](../../README.md) › [core](../README.md) › [extents](README.md)

# sgcl::extents\<IndexType, Extents...\>::extent

```cpp
constexpr index_type extent(rank_type r) const noexcept;
```

The extent of dimension `r` (below `rank()`): the static one or the value given.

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
    extents<int, 3, dynamic_extent> e(4);
    println("{} {}", e.extent(0), e.extent(1));
}
```

Output:

```text
3 4
```

## See also

- [sgcl::extents\<IndexType, Extents...\>](README.md)
