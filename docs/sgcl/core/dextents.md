[sgcl](../README.md) › [core](README.md)

# sgcl::dextents\<IndexType, Rank\>

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class IndexType, size_t Rank>
    using dextents = extents<IndexType, dynamic_extent, ..., dynamic_extent>;   // Rank times
}
```

C++23's `std::dextents`: the [extents](extents/README.md) of `Rank` dimensions, every one given at run time.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    dextents<int, 3> e(2, 3, 4);
    println("{} {}", e.rank_dynamic(), e.extent(2));
}
```

Output:

```text
3 4
```

## See also

- [dims](dims.md): the rank first, `size_t` by default
- [extents](extents/README.md)
- [sgcl::core](README.md)
