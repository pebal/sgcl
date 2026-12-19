[sgcl](../../README.md) › [core](../README.md) › [layout_right](../layout_right.md) › [mapping](README.md)

# sgcl::layout_right::mapping\<Extents\>::required_span_size

```cpp
constexpr index_type required_span_size() const noexcept;
```

The elements the mapping reaches: one past the largest offset (0 for an empty index space, 1 for rank 0).

## Parameters

None.

## Return value

The span size.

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
    layout_right::mapping<dims<3>> m(dims<3>(2, 3, 4));
    println("{}", m.required_span_size());
}
```

Output:

```text
24
```

## See also

- [sgcl::layout_right::mapping\<Extents\>](README.md)
