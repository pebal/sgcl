[sgcl](../../README.md) › [core](../README.md) › [layout_stride](../layout_stride.md) › [mapping](README.md)

# sgcl::layout_stride::mapping\<Extents\>::extents

```cpp
constexpr const extents_type& extents() const noexcept;
```

The mapping's extents.

## Parameters

None.

## Return value

The extents.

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
    println("{} {}", m.extents().rank(), m.extents().extent(2));
}
```

Output:

```text
3 4
```

## See also

- [sgcl::layout_stride::mapping\<Extents\>](README.md)
