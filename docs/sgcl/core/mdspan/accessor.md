[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::accessor

```cpp
constexpr const accessor_type& accessor() const noexcept;
```

The accessor, which turns a handle and an offset into a reference.

## Parameters

None.

## Return value

The accessor.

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
    int a[3] = {7, 8, 9};
    mdspan<int, dims<1>> m(a, 3);
    println("{}", m.accessor().access(m.data_handle(), 2));
}
```

Output:

```text
9
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
