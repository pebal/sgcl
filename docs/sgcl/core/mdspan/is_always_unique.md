[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::is_always_unique

```cpp
static constexpr bool is_always_unique();
```

Whether no two indices share an element for every value of the type: the mapping type's answer.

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
    println("{} {}", mdspan<int, dims<2>>::is_always_unique(), mdspan<int, dims<2>, layout_stride>::is_always_unique());
}
```

Output:

```text
true true
```

## See also

- [is_unique](is_unique.md)
- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
