[sgcl](../README.md) › [core](README.md)

# sgcl::submdspan_extents

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class IndexType, size_t... Extents, class... Slices>
    constexpr auto submdspan_extents(const extents<IndexType, Extents...>& src, Slices... slices);
}
```

The [extents](extents/README.md) of the part [submdspan](submdspan.md) would view: an index removes its dimension, the others keep the extent their slice gives (C++26).

## Parameters

| Parameter | Description |
|---|---|
| `src` | the extents |
| `slices` | one slice per dimension |

## Return value

The extents of the part.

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
    extents<int, 4, dynamic_extent> e(6);
    auto s = submdspan_extents(e, full_extent, std::pair{1, 5});
    println("{} {} {}", s.rank(), s.extent(0), s.extent(1));
    println("{}", decltype(s)::static_extent(0));
}
```

Output:

```text
2 4 4
4
```

## See also

- [submdspan](submdspan.md)
- [sgcl::core](README.md)
