[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::rank

```cpp
static constexpr size_t rank() noexcept;
```

The number of dimensions: `Rank`.

## Parameters

None.

## Return value

`Rank`.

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
    println("{} {}", mdslice<int>::rank(), mdslice<float, 3>::rank());
}
```

Output:

```text
2 3
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
