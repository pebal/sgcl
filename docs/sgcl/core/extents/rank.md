[sgcl](../../README.md) › [core](../README.md) › [extents](README.md)

# sgcl::extents\<IndexType, Extents...\>::rank

```cpp
static constexpr rank_type rank() noexcept;
```

The number of dimensions.

## Parameters

None.

## Return value

`sizeof...(Extents)`.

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
    println("{} {}", extents<int, 2, 3>::rank(), extents<int>::rank());
}
```

Output:

```text
2 0
```

## See also

- [sgcl::extents\<IndexType, Extents...\>](README.md)
