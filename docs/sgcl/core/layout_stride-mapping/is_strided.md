[sgcl](../../README.md) › [core](../README.md) › [layout_stride](../layout_stride.md) › [mapping](README.md)

# sgcl::layout_stride::mapping\<Extents\>::is_strided

```cpp
static constexpr bool is_strided() noexcept;
```

Whether each dimension steps by a constant stride.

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
    println("{}", m.is_strided());
}
```

Output:

```text
true
```

## See also

- [is_always_strided](is_always_strided.md)
- [sgcl::layout_stride::mapping\<Extents\>](README.md)
