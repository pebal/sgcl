[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::view

```cpp
mdspan<T, dextents<size_t, Rank>, layout_stride> view() const noexcept;
```

The same elements as an [mdspan](../mdspan/README.md) with `layout_stride`, for code written for `std::mdspan`. It holds no owner: the mdslice, or another holder of the elements, must outlive it. The strides must be above zero (a debug build stops otherwise).

## Parameters

None.

## Return value

The view.

## Complexity

Linear in `Rank`.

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
    vector<int> v = {1, 2, 3, 4, 5, 6};
    mdslice<int> m(v, {2, 3});
    auto s = m.view();
    println("{} {}", s.extent(1), s[std::array{1, 2}]);
}
```

Output:

```text
3 6
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
