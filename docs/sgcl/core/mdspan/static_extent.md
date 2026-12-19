[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::static_extent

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
    using M = mdspan<int, extents<int, 2, dynamic_extent>>;
    println("{} {}", M::static_extent(0), M::static_extent(1) == dynamic_extent);
}
```

Output:

```text
2 true
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
