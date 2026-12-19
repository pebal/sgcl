[sgcl](../../README.md) › [core](../README.md) › [layout_right](../layout_right.md)

# sgcl::layout_right::mapping\<Extents\>

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    struct layout_right {
        template<class Extents>
        class mapping;
    };
}
```

C++23's `std::layout_right::mapping`: the offsets of the layout row-major: the rightmost index has stride 1, each dimension's stride the product of the extents after it (C's arrays, the default of `mdspan`), for an index space of
[extents](../extents/README.md). A value of the extents, trivially
copyable; an offset is the sum of each index times its stride, computed inline. Converts from `layout_left`'s mapping of rank 0 or 1, `layout_stride`'s whose strides are this layout's.

## Template parameters

| Parameter | Description |
|---|---|
| `Extents` | A specialization of [extents](../extents/README.md); with static extents only, the size of the index space must be held by its index type. |

## Member types

| Type | Definition |
|---|---|
| `extents_type` | `Extents` |
| `index_type` | `Extents::index_type` |
| `size_type` | `Extents::size_type` |
| `rank_type` | `Extents::rank_type` |
| `layout_type` | `layout_right` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](layout_right-mapping.md) | the mapping of extents or of another mapping |
| `operator=` | copies the mapping; implicitly declared |
| [extents](extents.md) | the extents |
| [required_span_size](required_span_size.md) | one past the largest offset |
| [operator()](operator_call.md) | the offset of an index |
| [stride](stride.md) | the step along a dimension |
| [is_unique](is_unique.md), [is_exhaustive](is_exhaustive.md), [is_strided](is_strided.md) | the mapping's properties |
| [is_always_unique](is_always_unique.md), [is_always_exhaustive](is_always_exhaustive.md), [is_always_strided](is_always_strided.md) | the type's properties |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two mappings give the same offsets |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    layout_right::mapping<dims<3>> m(dims<3>(2, 3, 4));
    println("{} {}", m(1, 1, 1), m.required_span_size());
}
```

Output:

```text
17 24
```

## See also

- [layout_right](../layout_right.md): the layout
- [mdspan](../mdspan/README.md), [submdspan](../submdspan.md)
- [sgcl::core](../README.md)
