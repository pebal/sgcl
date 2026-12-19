[sgcl](../../README.md) › [core](../README.md)

# sgcl::extents\<IndexType, Extents...\>

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class IndexType, size_t... Extents>
    class extents;
}
```

`sgcl::extents` is C++23's `std::extents`: a multidimensional index space, the size of each dimension. An extent
written in the type is static and costs nothing in the object; one written `dynamic_extent` is given when the object
is made and stored, so `sizeof(extents<int, 3, dynamic_extent>)` is 4. The standard's own where the build has
`<mdspan>`, the library's own otherwise. [dextents](../dextents.md) and [dims](../dims.md) name the index spaces of
dynamic extents only.

## Template parameters

| Parameter | Description |
|---|---|
| `IndexType` | A signed or unsigned integer type for the indices and the extents. |
| `Extents` | Each dimension's extent, or `dynamic_extent` for one given at run time. |

## Member types

| Type | Definition |
|---|---|
| `index_type` | `IndexType` |
| `size_type` | `std::make_unsigned_t<IndexType>` |
| `rank_type` | `size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](extents.md) | the extents given at run time, or another index space's |

#### Observers

| Function | Description |
|---|---|
| [rank](rank.md) | the number of dimensions |
| [rank_dynamic](rank_dynamic.md) | the number of dimensions given at run time |
| [static_extent](static_extent.md) | an extent as the type gives it |
| [extent](extent.md) | an extent |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two index spaces are the same |

## Deduction guides

```cpp
template<class... Integrals>
explicit extents(Integrals...) -> extents<size_t, maybe-static-ext<Integrals>...>;
```

`size_t` extents, dynamic for an integer and static for an integral constant (C++26).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    extents<int, 4, dynamic_extent> e(7);
    println("{} {} {}", e.rank(), e.extent(0), e.extent(1));
    println("{} {}", sizeof(extents<int, 4, 8>), sizeof e);
    println("{}", e == dextents<long, 2>(4, 7));
}
```

Output:

```text
2 4 7
1 4
true
```

## See also

- [mdspan](../mdspan/README.md): a view whose index space they are
- [dextents](../dextents.md), [dims](../dims.md): dynamic extents only
- [README: Classes](../README.md#classes)
