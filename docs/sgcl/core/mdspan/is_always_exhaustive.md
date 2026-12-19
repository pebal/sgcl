[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::is_always_exhaustive

```cpp
static constexpr bool is_always_exhaustive();
```

Whether every element of `[0, required_span_size())` has an index for every value of the type: the mapping type's answer.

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
    println("{} {}", mdspan<int, dims<2>>::is_always_exhaustive(), mdspan<int, dims<2>, layout_stride>::is_always_exhaustive());
}
```

Output:

```text
true false
```

## See also

- [is_exhaustive](is_exhaustive.md)
- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
