[sgcl](../README.md) › [core](README.md)

# sgcl::full_extent_t

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    struct full_extent_t {
        explicit full_extent_t() = default;
    };

    inline constexpr full_extent_t full_extent{};
}
```

C++26's `std::full_extent_t` and its value `full_extent`: the slice of [submdspan](submdspan.md) that takes a whole
dimension.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    int a[6] = {1, 2, 3, 4, 5, 6};
    mdspan<int, dims<2>> m(a, 2, 3);
    auto column = submdspan(m, full_extent, 2);
    println("{} {}", column[std::array{0}], column[std::array{1}]);
}
```

Output:

```text
3 6
```

## See also

- [submdspan](submdspan.md), [strided_slice](strided_slice.md)
- [sgcl::core](README.md)
