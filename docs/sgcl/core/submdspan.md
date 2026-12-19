[sgcl](../README.md) › [core](README.md)

# sgcl::submdspan

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T, class Extents, class Layout, class Accessor, class... Slices>
    constexpr auto submdspan(const mdspan<T, Extents, Layout, Accessor>& src, Slices... slices);
}
```

A view of a part of `src`, one slice per dimension (C++26):

- an index: the dimension is removed, the view's rank one less;
- [full_extent](full_extent_t.md): the whole dimension;
- a pair of indices `{first, last}` (a `pair`, a `tuple`, an array of two): `[first, last)`;
- a [strided_slice](strided_slice.md) `{offset, extent, stride}`: every `stride`-th of `[offset, offset + extent)`.

The result views the same elements: its handle is `src`'s moved to the part's first element, its extents those the
slices give (static where they can be: a whole static dimension, a pair or a strided slice of integral constants),
its layout `src`'s where the part keeps it — `layout_right` when the slices are indices and then one unit-step
range and whole dimensions, `layout_left` the other way round — and `layout_stride` otherwise. The standard's own
where the build has it (`__cpp_lib_submdspan`), the library's own otherwise, for the standard's `mdspan` or the
library's; one difference from C++26's final wording: where it returns a padded layout (`layout_left_padded`,
`layout_right_padded`), the library's own returns `layout_stride` with the same strides, the same elements.

## How it works

The part's handle is one offset from `src`'s (the sum of each slice's first index times its stride); the
extents and the strides are computed once, the layout chosen at compile time from the slices' types. Nothing is
copied or allocated.

## Parameters

| Parameter | Description |
|---|---|
| `src` | the view |
| `slices` | one slice per dimension; each must lie inside its dimension |

## Return value

The view of the part.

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
    int a[12];
    for (int i : range(12)) {
        a[i] = i;
    }
    mdspan<int, dims<2>> m(a, 3, 4);
    auto row = submdspan(m, 1, full_extent);                      // rank 1: row 1
    auto block = submdspan(m, std::pair{1, 3}, std::pair{2, 4});  // rows 1..2, columns 2..3
    auto odd = submdspan(m, full_extent, strided_slice{1, 3, 2}); // columns 1 and 3
    println("{} {}", row[std::array{3}], block[std::array{1, 0}]);
    println("{}x{} {}", odd.extent(0), odd.extent(1), odd[std::array{2, 1}]);
}
```

Output:

```text
7 10
3x2 11
```

## See also

- [submdspan_extents](submdspan_extents.md): the extents alone
- [strided_slice](strided_slice.md), [full_extent](full_extent_t.md)
- [mdspan](mdspan/README.md), [sgcl::core](README.md)
