[sgcl](../../README.md) › [core](../README.md) › [extents](README.md)

# sgcl::extents\<IndexType, Extents...\>::rank_dynamic

```cpp
static constexpr rank_type rank_dynamic() noexcept;
```

The number of dimensions whose extent is given at run time: what the object stores.

## Parameters

None.

## Return value

The number of dynamic extents.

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
    println("{} {}", dextents<int, 3>::rank_dynamic(), extents<int, 2, dynamic_extent>::rank_dynamic());
}
```

Output:

```text
3 1
```

## See also

- [sgcl::extents\<IndexType, Extents...\>](README.md)
