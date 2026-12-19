[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::is_strided

```cpp
constexpr bool is_strided() const;
```

Whether each dimension steps by a constant stride: the mapping's answer for its extents.

## Parameters

None.

## Return value

The answer.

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
    int a[16] = {};
    mdspan<int, dims<2>> m(a, 2, 3);
    layout_stride::mapping<dims<2>> gaps(dims<2>(2, 3), std::array{5, 1});
    mdspan<int, dims<2>, layout_stride> s(a, gaps);
    println("{} {}", m.is_strided(), s.is_strided());
}
```

Output:

```text
true true
```

## See also

- [is_always_strided](is_always_strided.md)
- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
