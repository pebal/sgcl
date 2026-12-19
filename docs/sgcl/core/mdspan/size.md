[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::size

```cpp
constexpr size_type size() const noexcept;
```

The number of elements: the product of the extents (1 for rank 0).

## Parameters

None.

## Return value

The product of the extents.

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
    int a[12] = {};
    mdspan<int, dims<3>> m(a, 2, 3, 2);
    println("{}", m.size());
}
```

Output:

```text
12
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
