[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::rank_dynamic

```cpp
static constexpr rank_type rank_dynamic() noexcept;
```

The number of dimensions whose extent is given at run time.

## Parameters

None.

## Return value

`extents_type::rank_dynamic()`.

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
    println("{}", mdspan<int, extents<int, 2, dynamic_extent, 4>>::rank_dynamic());
}
```

Output:

```text
1
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
