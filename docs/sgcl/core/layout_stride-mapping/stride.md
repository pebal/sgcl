[sgcl](../../README.md) › [core](../README.md) › [layout_stride](../layout_stride.md) › [mapping](README.md)

# sgcl::layout_stride::mapping\<Extents\>::stride

```cpp
constexpr index_type stride(rank_type r) const noexcept;
```

The step in offsets along dimension `r`.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the rank index |

## Return value

The stride.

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
    layout_stride::mapping<dims<3>> m(dims<3>(2, 3, 4), std::array{20, 5, 1});
    println("{} {} {}", m.stride(0), m.stride(1), m.stride(2));
}
```

Output:

```text
20 5 1
```

## See also

- [sgcl::layout_stride::mapping\<Extents\>](README.md)
