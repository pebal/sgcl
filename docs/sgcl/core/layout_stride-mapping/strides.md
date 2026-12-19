[sgcl](../../README.md) › [core](../README.md) › [layout_stride](../layout_stride.md) › [mapping](README.md)

# sgcl::layout_stride::mapping\<Extents\>::strides

```cpp
constexpr std::array<index_type, rank> strides() const noexcept;
```

Every stride, by dimension.

## Parameters

None.

## Return value

The strides.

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
    auto s = m.strides();
    println("{} {} {}", s[0], s[1], s[2]);
}
```

Output:

```text
20 5 1
```

## See also

- [sgcl::layout_stride::mapping\<Extents\>](README.md)
