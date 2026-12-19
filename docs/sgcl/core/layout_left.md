[sgcl](../README.md) › [core](README.md)

# sgcl::layout_left

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    struct layout_left {
        template<class Extents>
        class mapping;
    };
}
```

C++23's `std::layout_left`: the layout column-major: the leftmost index has stride 1, each dimension's stride the product of the extents before it (Fortran's arrays, BLAS and LAPACK). An empty policy, whose [mapping](layout_left-mapping/README.md) for given
[extents](extents/README.md) turns an index into an offset. The standard's own where the build has `<mdspan>`, the
library's own otherwise.

## Member types

| Type | Definition |
|---|---|
| [mapping\<Extents\>](layout_left-mapping/README.md) | the mapping of the layout for an index space |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    int a[60] = {};
    layout_left::mapping<dims<3>> m(dims<3>(2, 3, 4));
    println("{} {} {}", m.stride(0), m.stride(1), m.stride(2));
    mdspan<int, dims<3>, layout_left> view(a, m);
    println("{}", view.mapping()(1, 2, 3));
}
```

Output:

```text
1 2 6
23
```

## See also

- [mapping](layout_left-mapping/README.md): the offsets
- [layout_right](layout_right.md), [layout_left](layout_left.md), [layout_stride](layout_stride.md)
- [mdspan](mdspan/README.md), [sgcl::core](README.md)
