[sgcl](../../README.md) › [core](../README.md) › [layout_right](../layout_right.md) › [mapping](README.md)

# sgcl::layout_right::mapping\<Extents\>::mapping

```cpp
constexpr mapping() noexcept = default;                                                // (1)
constexpr mapping(const extents_type& e) noexcept;                                     // (2)
template<class OtherExtents>
constexpr explicit(see below) mapping(const mapping<OtherExtents>& other) noexcept;    // (3)
template<class OtherExtents>
constexpr explicit(see below)
mapping(const layout_left::mapping<OtherExtents>& other) noexcept;                     // (4)
template<class OtherExtents>
constexpr explicit(extents_type::rank() > 0)
mapping(const layout_stride::mapping<OtherExtents>& other);                            // (5)
```

1. The default extents (every dynamic one 0).
2. The extents; the size of the index space must be held by the index type.
3. The same layout's mapping of other extents (to dynamic ones implicitly).
4. `layout_left`'s mapping, of rank 0 or 1 only (the two are the same there).
5. `layout_stride`'s mapping whose strides are this layout's (a debug build stops otherwise).

## Parameters

| Parameter | Description |
|---|---|
| `e` | the extents |
| `other` | the mapping to take |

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
    layout_right::mapping<dims<2>> m(dims<2>(3, 4));
    layout_right::mapping<extents<int, 3, 4>> s(extents<int, 3, 4>{});
    println("{} {}", m.required_span_size(), m == s);
}
```

Output:

```text
12 true
```

## See also

- [sgcl::layout_right::mapping\<Extents\>](README.md)
