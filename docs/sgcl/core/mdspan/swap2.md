[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::swap (sgcl::mdspan)

```cpp
friend constexpr void swap(mdspan& x, mdspan& y) noexcept;
```

Exchanges the views: their handles, mappings and accessors (the elements are not touched).

## Parameters

| Parameter | Description |
|---|---|
| `x, y` | the views |

## Return value

None.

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
    int a[2] = {1, 2};
    int b[3] = {3, 4, 5};
    mdspan<int, dims<1>> x(a, 2), y(b, 3);
    swap(x, y);
    println("{} {}", x.extent(0), y[std::array{1}]);
}
```

Output:

```text
3 2
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
