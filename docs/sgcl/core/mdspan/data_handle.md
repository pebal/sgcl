[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::data_handle

```cpp
constexpr const data_handle_type& data_handle() const noexcept;
```

The handle of the elements: a pointer with `default_accessor`.

## Parameters

None.

## Return value

The handle.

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
    int a[4] = {};
    mdspan<int, dims<1>> m(a, 4);
    println("{}", m.data_handle() == a);
}
```

Output:

```text
true
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
