[sgcl](../../README.md) › [core](../README.md) › [extents](README.md)

# sgcl::extents\<IndexType, Extents...\>::extents

```cpp
constexpr extents() noexcept = default;                                     // (1)
template<class OtherIndexType, size_t... OtherExtents>
constexpr explicit(see below)
extents(const extents<OtherIndexType, OtherExtents...>& other) noexcept;    // (2)
template<class... OtherIndexTypes>
constexpr explicit extents(OtherIndexTypes... exts) noexcept;               // (3)
template<class OtherIndexType, size_t N>
constexpr explicit(N != rank_dynamic())
extents(std::span<OtherIndexType, N> exts) noexcept;                        // (4)
template<class OtherIndexType, size_t N>
constexpr explicit(N != rank_dynamic())
extents(const std::array<OtherIndexType, N>& exts) noexcept;                // (5)
```

1. Every dynamic extent 0.
2. Another index space of the same rank: its static extents must agree with this one's (a debug build stops
   otherwise); explicit where a static extent is taken from a dynamic one or the index type narrows.
3. The dynamic extents alone, or every extent (the static ones as the type says).
4. (5) The same as a span or an array.

An extent must be non-negative and held by `IndexType`.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the index space to take |
| `exts` | the extents |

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
    extents<int, 3, dynamic_extent> a(4);      // the dynamic extent alone
    extents<int, 3, dynamic_extent> b(3, 4);   // every extent
    dextents<long, 2> c = a;                   // to dynamic extents
    println("{} {} {}", a == b, c.extent(0), c.extent(1));
}
```

Output:

```text
true 3 4
```

## See also

- [sgcl::extents\<IndexType, Extents...\>](README.md)
