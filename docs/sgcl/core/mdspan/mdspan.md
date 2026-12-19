[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::mdspan

```cpp
constexpr mdspan();                                                                           // (1)
template<class... OtherIndexTypes>
constexpr explicit mdspan(data_handle_type p, OtherIndexTypes... exts);                       // (2)
template<class OtherIndexType, size_t N>
constexpr explicit(N != rank_dynamic()) mdspan(data_handle_type p,                            // (3)
                                               std::span<OtherIndexType, N> exts);
template<class OtherIndexType, size_t N>
constexpr explicit(N != rank_dynamic()) mdspan(data_handle_type p,                            // (4)
                                               const std::array<OtherIndexType, N>& exts);
constexpr mdspan(data_handle_type p, const extents_type& ext);                                // (5)
constexpr mdspan(data_handle_type p, const mapping_type& m);                                  // (6)
constexpr mdspan(data_handle_type p, const mapping_type& m, const accessor_type& a);          // (7)
template<class OtherT, class OtherExtents, class OtherLayout, class OtherAccessor>
constexpr explicit(see below)
mdspan(const mdspan<OtherT, OtherExtents, OtherLayout, OtherAccessor>& other);                // (8)
```

Views the elements at `p` as a multidimensional array; nothing is copied and nothing is held.

1. Empty: a null handle, every dynamic extent 0. Only when `rank_dynamic() > 0`.
2. The dynamic extents, or every extent (the static ones as the type says them), as integers.
3. (4) The same as a span or an array of them.
5. Of extents made beforehand.
6. Of a mapping (a layout with its extents and, for `layout_stride`, its strides).
7. Of a mapping and an accessor.
8. A view of another `mdspan`'s elements: to `const T`, to dynamic extents, between layouts that convert;
   explicit where the conversion of the mapping or the accessor is.

The elements `[0, mapping.required_span_size())` from `p` must be there for the view's life.

## Parameters

| Parameter | Description |
|---|---|
| `p` | the first element |
| `exts` | the extents |
| `ext` | the extents |
| `m` | the mapping |
| `a` | the accessor |
| `other` | the view to convert |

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
    int a[6] = {1, 2, 3, 4, 5, 6};
    mdspan<int, dims<2>> m(a, 2, 3);
    mdspan<int, extents<int, 3, 2>> n(a);   // every extent static
    mdspan<const int, dims<2>> view = m;   // to const
    println("{} {} {}", m[std::array{1, 2}], n[std::array{2, 1}], view[std::array{0, 0}]);
}
```

Output:

```text
6 6 1
```

## See also

- [extents](../extents/README.md), [layout_stride](../layout_stride.md)
- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
