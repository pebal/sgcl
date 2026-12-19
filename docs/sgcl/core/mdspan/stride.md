[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::stride

```cpp
constexpr index_type stride(rank_type r) const;
```

The step in elements between neighbours along dimension `r`: the mapping's.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the rank index |

## Return value

The stride.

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
    mdspan<int, dims<2>> right(a, 2, 3);
    mdspan<int, dims<2>, layout_left> left(a, 2, 3);
    println("{} {} | {} {}", right.stride(0), right.stride(1), left.stride(0), left.stride(1));
}
```

Output:

```text
3 1 | 1 2
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
