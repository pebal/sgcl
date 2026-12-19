[sgcl](../../README.md) › [core](../README.md) › [layout_right](../layout_right.md) › [mapping](README.md)

# sgcl::layout_right::mapping\<Extents\>::is_exhaustive

```cpp
static constexpr bool is_exhaustive() noexcept;
```

Whether every offset below `required_span_size()` is some index's.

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
    layout_right::mapping<dims<3>> m(dims<3>(2, 3, 4));
    println("{}", m.is_exhaustive());
}
```

Output:

```text
true
```

## See also

- [is_always_exhaustive](is_always_exhaustive.md)
- [sgcl::layout_right::mapping\<Extents\>](README.md)
