[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::empty

```cpp
[[nodiscard]] constexpr bool empty() const noexcept;
```

Whether an extent is 0: the view has no elements.

## Parameters

None.

## Return value

`size() == 0`.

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
    int a[4] = {};
    println("{} {}", mdspan<int, dims<2>>(a, 2, 2).empty(), mdspan<int, dims<2>>(a, 0, 2).empty());
}
```

Output:

```text
false true
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
