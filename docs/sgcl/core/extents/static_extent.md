[sgcl](../../README.md) › [core](../README.md) › [extents](README.md)

# sgcl::extents\<IndexType, Extents...\>::static_extent

```cpp
static constexpr size_t static_extent(rank_type r) noexcept;
```

The extent of dimension `r` as the type gives it: `dynamic_extent` for one given at run time.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the rank index |

## Return value

The static extent.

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
    using E = extents<int, 3, dynamic_extent>;
    println("{} {}", E::static_extent(0), E::static_extent(1) == dynamic_extent);
}
```

Output:

```text
3 true
```

## See also

- [sgcl::extents\<IndexType, Extents...\>](README.md)
