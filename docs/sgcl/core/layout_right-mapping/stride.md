[sgcl](../../README.md) › [core](../README.md) › [layout_right](../layout_right.md) › [mapping](README.md)

# sgcl::layout_right::mapping\<Extents\>::stride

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
    layout_right::mapping<dims<3>> m(dims<3>(2, 3, 4));
    println("{} {} {}", m.stride(0), m.stride(1), m.stride(2));
}
```

Output:

```text
12 4 1
```

## See also

- [sgcl::layout_right::mapping\<Extents\>](README.md)
