[sgcl](../../README.md) › [core](../README.md) › [layout_right](../layout_right.md) › [mapping](README.md)

# sgcl::layout_right::mapping\<Extents\>::operator()

```cpp
template<class... Indices>
constexpr index_type operator()(Indices... i) const noexcept;
```

The offset of a multidimensional index: the sum of each index times its stride. The indices must lie inside the extents (a debug build stops otherwise).

## Parameters

| Parameter | Description |
|---|---|
| `i` | one index per dimension |

## Return value

The offset.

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
    println("{} {}", m(0, 0, 0), m(1, 2, 3));
}
```

Output:

```text
0 23
```

## See also

- [sgcl::layout_right::mapping\<Extents\>](README.md)
