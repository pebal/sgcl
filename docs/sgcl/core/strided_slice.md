[sgcl](../README.md) › [core](README.md)

# sgcl::strided_slice\<OffsetType, ExtentType, StrideType\>

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class OffsetType, class ExtentType, class StrideType>
    struct strided_slice {
        using offset_type = OffsetType;
        using extent_type = ExtentType;
        using stride_type = StrideType;

        OffsetType offset{};
        ExtentType extent{};
        StrideType stride{};
    };
}
```

C++26's `std::strided_slice`: a slice of [submdspan](submdspan.md), every `stride`-th index of
`[offset, offset + extent)`: `1 + (extent - 1) / stride` of them, none when `extent` is 0. An aggregate,
`strided_slice{1, 6, 2}`; a member of an integral constant's type makes the part's extent static.

## Member objects

| Member | Description |
|---|---|
| `offset` | the first index |
| `extent` | the length of the range the slice steps through (not the count of its indices) |
| `stride` | the step, above zero when `extent` is not 0 |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    int a[10];
    for (int i : range(10)) {
        a[i] = i;
    }
    mdspan<int, dims<1>> m(a, 10);
    auto s = submdspan(m, strided_slice{1, 6, 2});
    for (size_t i = 0; i < s.extent(0); ++i) {
        print("{} ", s[std::array{i}]);
    }
    println();
}
```

Output:

```text
1 3 5 
```

## See also

- [submdspan](submdspan.md), [full_extent](full_extent_t.md)
- [sgcl::core](README.md)
