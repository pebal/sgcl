[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::mapping

```cpp
constexpr const mapping_type& mapping() const noexcept;
```

The mapping: the layout with the extents, which turns an index into an offset.

## Parameters

None.

## Return value

The mapping.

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
    mdspan<int, dims<2>, layout_left> m(a, 2, 3);
    println("{} {}", m.mapping()(1, 2), m.mapping().required_span_size());
}
```

Output:

```text
5 6
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
