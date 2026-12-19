[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::is_always_strided

```cpp
static constexpr bool is_always_strided();
```

Whether each dimension steps by a constant stride for every value of the type: the mapping type's answer.

## Parameters

None.

## Return value

The answer.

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
    println("{} {}", mdspan<int, dims<2>>::is_always_strided(), mdspan<int, dims<2>, layout_stride>::is_always_strided());
}
```

Output:

```text
true true
```

## See also

- [is_strided](is_strided.md)
- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
