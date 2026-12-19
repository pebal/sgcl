[sgcl](../../README.md) › [core](../README.md) › [layout_stride](../layout_stride.md) › [mapping](README.md)

# sgcl::operator== (sgcl::layout_stride::mapping)

```cpp
template<class OtherMapping>
friend constexpr bool operator==(const mapping& a, const OtherMapping& b) noexcept;
```

Whether two mappings give every index the same offset: the same extents, the other's offset of index 0 zero, and the same strides; the other any strided mapping of the same rank.

## Parameters

| Parameter | Description |
|---|---|
| `a, b` | the mappings |

## Return value

Whether they are equal.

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
    layout_stride::mapping<dims<2>> m(dims<2>(3, 4), std::array{4, 1});
    println("{} {}", m == layout_right::mapping<dims<2>>(dims<2>(3, 4)), m == layout_left::mapping<dims<2>>(dims<2>(3, 4)));
}
```

Output:

```text
true false
```

## See also

- [sgcl::layout_stride::mapping\<Extents\>](README.md)
