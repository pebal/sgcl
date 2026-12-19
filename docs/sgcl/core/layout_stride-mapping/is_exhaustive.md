[sgcl](../../README.md) › [core](../README.md) › [layout_stride](../layout_stride.md) › [mapping](README.md)

# sgcl::layout_stride::mapping\<Extents\>::is_exhaustive

```cpp
constexpr bool is_exhaustive() const noexcept;
```

Whether every offset below `required_span_size()` is some index's. For `layout_stride`: whether the span is exactly the size of the index space (the definition, as libc++ 23 answers; C++23's wording asked for an order of strides 1, e0, e0 e1, ..., which said no for an empty space).

## Parameters

None.

## Return value

The answer.

## Complexity

Linear in the rank.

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
    println("{}", m.is_exhaustive());
}
```

Output:

```text
false
```

## See also

- [is_always_exhaustive](is_always_exhaustive.md)
- [sgcl::layout_stride::mapping\<Extents\>](README.md)
