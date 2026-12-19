[sgcl](../../README.md) › [core](../README.md) › [layout_right](../layout_right.md) › [mapping](README.md)

# sgcl::layout_right::mapping\<Extents\>::extents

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
    layout_right::mapping<dims<3>> m(dims<3>(2, 3, 4));
    println("{} {}", m.extents().rank(), m.extents().extent(2));
}
```

Output:

```text
3 4
```

## See also

- [sgcl::layout_right::mapping\<Extents\>](README.md)
