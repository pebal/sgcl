[sgcl](../../README.md) › [core](../README.md) › [layout_stride](../layout_stride.md)

# sgcl::layout_stride::mapping\<Extents\>

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    struct layout_stride {
        template<class Extents>
        class mapping;
    };
}
```

C++23's `std::layout_stride::mapping`: the offsets of the layout strides of one's own, given with the extents: a part of a larger array, a transposition, padded rows, for an index space of
[extents](../extents/README.md). A value of the extents and the strides, trivially
copyable; an offset is the sum of each index times its stride, computed inline. Converts from any mapping whose layout is always unique and strided (`layout_left`'s, `layout_right`'s).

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
| `layout_type` | `layout_stride` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](layout_stride-mapping.md) | the mapping of extents, with strides, or of another mapping |
| `operator=` | copies the mapping; implicitly declared |
| [extents](extents.md) | the extents |
| [required_span_size](required_span_size.md) | one past the largest offset |
| [operator()](operator_call.md) | the offset of an index |
| [stride](stride.md) | the step along a dimension |
| [strides](strides.md) | every stride |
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
    layout_stride::mapping<dims<3>> m(dims<3>(2, 3, 4), std::array{20, 5, 1});
    println("{} {}", m(1, 1, 1), m.required_span_size());
}
```

Output:

```text
26 34
```

## See also

- [layout_stride](../layout_stride.md): the layout
- [mdspan](../mdspan/README.md), [submdspan](../submdspan.md)
- [sgcl::core](../README.md)
