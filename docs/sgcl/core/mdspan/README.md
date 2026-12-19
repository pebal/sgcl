[sgcl](../../README.md) › [core](../README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T, class Extents, class LayoutPolicy = layout_right, class AccessorPolicy = default_accessor<T>>
    class mdspan;
}
```

`sgcl::mdspan` is C++23's `std::mdspan`: a view of elements as a multidimensional array — a handle of the
elements (a pointer), a mapping from an index to an offset (the layout with the extents) and an accessor. It holds
nothing: whoever owns the elements keeps them for the view's life. It is the standard's own where the standard
library of the build has `<mdspan>` (its feature-test macro), the library's own otherwise, written from the
standard's wording, with C++26's deduction of static extents from integral constants; the same names either way,
so code written for one compiles with the other.

A C++20 program indexes it with an array or a span of indices, `m[std::array{i, j}]`: C++20 has no `operator[]` of
several arguments. For a view that holds its elements' owner, as a `slice` does, and is indexed `m(i, j)` in any
standard: [mdslice](../mdslice/README.md).

## Rules

- A view: a copy copies the handle, the mapping and the accessor; the elements are never copied or owned.
- The elements must outlive it: a view of a `vector`'s buffer is valid while the vector holds the buffer.
- Thread safety is that of a pointer: concurrent readers of the elements, or one writer, with the program's own
  synchronization.

## How it works

An access is the mapping's arithmetic — the sum of each index times its stride, inline — and the accessor's
`p[offset]`; static extents are constants the compiler folds. Nothing is allocated or checked in a release build;
a debug build of the library's own stops on an index outside the extents.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the elements: a complete object type, not an array or an abstract class. |
| `Extents` | A specialization of [extents](../extents/README.md): the rank, the index type and which extents are static. |
| `LayoutPolicy` | How an index becomes an offset: [layout_right](../layout_right.md) (row-major, the default), [layout_left](../layout_left.md) (column-major), [layout_stride](../layout_stride.md) (strides of one's own). |
| `AccessorPolicy` | How a handle and an offset become a reference: [default_accessor](../default_accessor/README.md) (a pointer and `p[i]`). |

## Member types

| Type | Definition |
|---|---|
| `extents_type` | `Extents` |
| `layout_type` | `LayoutPolicy` |
| `accessor_type` | `AccessorPolicy` |
| `mapping_type` | `LayoutPolicy::mapping<Extents>` |
| `element_type` | `T` |
| `value_type` | `std::remove_cv_t<T>` |
| `index_type` | `Extents::index_type` |
| `size_type` | `Extents::size_type` |
| `rank_type` | `Extents::rank_type` |
| `data_handle_type` | `AccessorPolicy::data_handle_type` (`T*`) |
| `reference` | `AccessorPolicy::reference` (`T&`) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](mdspan.md) | views the elements at a handle with extents or a mapping |
| `operator=` | copies the view; implicitly declared |

#### Element access

| Function | Description |
|---|---|
| [operator[]](operator_at.md) | the element at a multidimensional index |

#### Observers

| Function | Description |
|---|---|
| [size](size.md) | the number of elements |
| [empty](empty.md) | checks whether an extent is 0 |
| [rank](rank.md) | the number of dimensions |
| [rank_dynamic](rank_dynamic.md) | the number of dimensions given at run time |
| [static_extent](static_extent.md) | an extent as the type gives it |
| [extent](extent.md) | an extent |
| [extents](extents.md) | the extents |
| [data_handle](data_handle.md) | the handle of the elements |
| [mapping](mapping.md) | the mapping |
| [accessor](accessor.md) | the accessor |
| [stride](stride.md) | the step along a dimension |
| [is_unique](is_unique.md), [is_exhaustive](is_exhaustive.md), [is_strided](is_strided.md) | the mapping's properties |
| [is_always_unique](is_always_unique.md), [is_always_exhaustive](is_always_exhaustive.md), [is_always_strided](is_always_strided.md) | the mapping type's properties |

## Non-member functions

| Function | Description |
|---|---|
| [swap](swap2.md) | exchanges two views |
| [submdspan](../submdspan.md) | a view of a part: indices, ranges, strided ranges, whole dimensions |

## Deduction guides

```cpp
template<class CArray>
requires(std::is_array_v<CArray> && std::rank_v<CArray> == 1)
mdspan(CArray&) -> mdspan<std::remove_all_extents_t<CArray>, extents<size_t, std::extent_v<CArray, 0>>>;

template<class Pointer>
requires(std::is_pointer_v<std::remove_reference_t<Pointer>>)
mdspan(Pointer&&) -> mdspan<std::remove_pointer_t<std::remove_reference_t<Pointer>>, extents<size_t>>;

template<class T, class... Integrals>
requires((std::is_convertible_v<Integrals, size_t> && ...) && sizeof...(Integrals) > 0)
explicit mdspan(T*, Integrals...) -> mdspan<T, extents<size_t, maybe-static-ext<Integrals>...>>;
```

and the forms of a span, an array, extents, a mapping, and a mapping with an accessor. An integral constant
(`std::integral_constant<size_t, 4>()`) gives a static extent, any other integer a dynamic one (C++26; the
standard's own in a C++23 build gives a dynamic one).

## Complexity

Every member: constant (`empty`: linear in the rank).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    vector<double> pixels(6);
    mdspan<double, dims<2>> image(pixels.data(), 2, 3);   // 2 rows, 3 columns
    for (size_t r = 0; r < image.extent(0); ++r) {
        for (size_t c = 0; c < image.extent(1); ++c) {
            image[std::array{r, c}] = double(10 * r + c);
        }
    }
    println("{}", pixels);

    // the same elements column by column
    mdspan<double, dims<2>, layout_left> columns(pixels.data(), 3, 2);
    println("{} {}", columns[std::array{1, 0}], columns[std::array{0, 1}]);

    auto row = submdspan(image, 1, full_extent);
    println("{} {}", row.rank(), row[std::array{2}]);
}
```

Output:

```text
[0, 1, 2, 10, 11, 12]
1 10
1 12
```

## See also

- [mdslice](../mdslice/README.md): a view that holds its elements' owner
- [extents](../extents/README.md), [layout_right](../layout_right.md), [layout_left](../layout_left.md),
  [layout_stride](../layout_stride.md), [default_accessor](../default_accessor/README.md)
- [submdspan](../submdspan.md): a view of a part
- [README: Classes](../README.md#classes)
