[sgcl](../README.md) › [core](README.md)

# sgcl::dims\<Rank, IndexType\>

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<size_t Rank, class IndexType = size_t>
    using dims = dextents<IndexType, Rank>;
}
```

C++26's `std::dims`: [dextents](dextents.md) with the rank first and `size_t` indices by default, `mdspan<float, dims<2>>`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    float a[6] = {};
    mdspan<float, dims<2>> m(a, 2, 3);
    println("{} {}", m.rank(), sizeof(dims<2>));
}
```

Output:

```text
2 16
```

## See also

- [dextents](dextents.md)
- [mdspan](mdspan/README.md)
- [sgcl::core](README.md)
