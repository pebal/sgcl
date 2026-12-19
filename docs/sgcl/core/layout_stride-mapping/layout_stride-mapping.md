[sgcl](../../README.md) › [core](../README.md) › [layout_stride](../layout_stride.md) › [mapping](README.md)

# sgcl::layout_stride::mapping\<Extents\>::mapping

```cpp
constexpr mapping() noexcept;                                                                    // (1)
template<class OtherIndexType>
constexpr mapping(const extents_type& e, std::span<OtherIndexType, rank> s) noexcept;            // (2)
template<class OtherIndexType>
constexpr mapping(const extents_type& e, const std::array<OtherIndexType, rank>& s) noexcept;    // (3)
template<class StridedLayoutMapping>
constexpr explicit(see below) mapping(const StridedLayoutMapping& other) noexcept;               // (4)
```

1. `layout_right`'s strides for the extents.
2. (3) The extents and a stride per dimension, each above zero; no two indices may share an offset (the strides
   of some order of the dimensions must each be at least the previous one times its extent).
4. Another mapping's extents and strides: one whose layout is always unique and strided, its offset of index 0
   zero; implicit from `layout_left`'s, `layout_right`'s and `layout_stride`'s.

## Parameters

| Parameter | Description |
|---|---|
| `e` | the extents |
| `s` | the strides |
| `other` | the mapping to take |

## Complexity

Linear in the rank.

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
    layout_stride::mapping<dims<2>> padded(dims<2>(3, 4), std::array{5, 1});   // rows of 4 in rows of 5
    layout_stride::mapping<dims<2>> right = layout_right::mapping<dims<2>>(dims<2>(3, 4));
    println("{} {}", padded.stride(0), right.stride(0));
}
```

Output:

```text
5 4
```

## See also

- [sgcl::layout_stride::mapping\<Extents\>](README.md)
