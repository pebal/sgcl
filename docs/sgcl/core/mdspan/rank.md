[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::rank

```cpp
static constexpr rank_type rank() noexcept;
```

The number of dimensions.

## Parameters

None.

## Return value

`extents_type::rank()`.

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
    println("{}", mdspan<int, dims<3>>::rank());
}
```

Output:

```text
3
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
