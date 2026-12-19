[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::extents

```cpp
constexpr const extents_type& extents() const noexcept;
```

The view's extents (its mapping's).

## Parameters

None.

## Return value

The extents.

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
    mdspan<int, extents<int, 2, dynamic_extent>> m(a, 3);
    auto e = m.extents();
    println("{} {} {}", e.rank(), e.extent(0), e.extent(1));
}
```

Output:

```text
2 2 3
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
