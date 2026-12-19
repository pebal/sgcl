[sgcl](../../README.md) › [core](../README.md) › [layout_right](../layout_right.md) › [mapping](README.md)

# sgcl::operator== (sgcl::layout_right::mapping)

```cpp
template<class OtherExtents>
friend constexpr bool operator==(const mapping& a, const mapping<OtherExtents>& b) noexcept;
```

Whether two mappings of the layout are the same: their extents equal.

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
    layout_right::mapping<dims<2>> a(dims<2>(3, 4));
    layout_right::mapping<extents<int, 3, 4>> b;
    println("{}", a == b);
}
```

Output:

```text
true
```

## See also

- [sgcl::layout_right::mapping\<Extents\>](README.md)
