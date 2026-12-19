[sgcl](../README.md) › [core](README.md)

# sgcl::layout_stride

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    struct layout_stride {
        template<class Extents>
        class mapping;
    };
}
```

C++23's `std::layout_stride`: the layout strides of one's own, given with the extents: a part of a larger array, a transposition, padded rows. An empty policy, whose [mapping](layout_stride-mapping/README.md) for given
[extents](extents/README.md) turns an index into an offset. The standard's own where the build has `<mdspan>`, the
library's own otherwise.

## Member types

| Type | Definition |
|---|---|
| [mapping\<Extents\>](layout_stride-mapping/README.md) | the mapping of the layout for an index space |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    int a[60] = {};
    layout_stride::mapping<dims<3>> m(dims<3>(2, 3, 4), std::array{20, 5, 1});
    println("{} {} {}", m.stride(0), m.stride(1), m.stride(2));
    mdspan<int, dims<3>, layout_stride> view(a, m);
    println("{}", view.mapping()(1, 2, 3));
}
```

Output:

```text
20 5 1
33
```

## See also

- [mapping](layout_stride-mapping/README.md): the offsets
- [layout_right](layout_right.md), [layout_left](layout_left.md), [layout_stride](layout_stride.md)
- [mdspan](mdspan/README.md), [sgcl::core](README.md)
