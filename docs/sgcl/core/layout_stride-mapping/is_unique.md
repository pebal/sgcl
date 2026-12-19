[sgcl](../../README.md) › [core](../README.md) › [layout_stride](../layout_stride.md) › [mapping](README.md)

# sgcl::layout_stride::mapping\<Extents\>::is_unique

```cpp
static constexpr bool is_unique() noexcept;
```

Whether no two indices share an offset.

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
    layout_stride::mapping<dims<3>> m(dims<3>(2, 3, 4), std::array{20, 5, 1});
    println("{}", m.is_unique());
}
```

Output:

```text
true
```

## See also

- [is_always_unique](is_always_unique.md)
- [sgcl::layout_stride::mapping\<Extents\>](README.md)
