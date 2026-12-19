[sgcl](../../README.md) › [core](../README.md) › [layout_stride](../layout_stride.md) › [mapping](README.md)

# sgcl::layout_stride::mapping\<Extents\>::is_always_exhaustive

```cpp
static constexpr bool is_always_exhaustive() noexcept;
```

Whether every offset below `required_span_size()` is some index's for every mapping of the type.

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
    println("{}", layout_stride::mapping<dims<2>>::is_always_exhaustive());
}
```

Output:

```text
false
```

## See also

- [is_exhaustive](is_exhaustive.md)
- [sgcl::layout_stride::mapping\<Extents\>](README.md)
