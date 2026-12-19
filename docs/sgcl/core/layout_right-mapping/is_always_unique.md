[sgcl](../../README.md) › [core](../README.md) › [layout_right](../layout_right.md) › [mapping](README.md)

# sgcl::layout_right::mapping\<Extents\>::is_always_unique

```cpp
static constexpr bool is_always_unique() noexcept;
```

Whether no two indices share an offset for every mapping of the type.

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
    println("{}", layout_right::mapping<dims<2>>::is_always_unique());
}
```

Output:

```text
true
```

## See also

- [is_unique](is_unique.md)
- [sgcl::layout_right::mapping\<Extents\>](README.md)
