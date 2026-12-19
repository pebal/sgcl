[sgcl](../../README.md) › [core](../README.md) › [mdspan](README.md)

# sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>::operator[]

```cpp
template<class OtherIndexType>
constexpr reference operator[](std::span<OtherIndexType, rank()> indices) const;            // (1)
template<class OtherIndexType>
constexpr reference operator[](const std::array<OtherIndexType, rank()>& indices) const;    // (2)
template<class... OtherIndexTypes>
constexpr reference operator[](OtherIndexTypes... indices) const;                           // (3), C++23
```

The element at a multidimensional index: the accessor's `access(data_handle(), mapping()(indices...))`. The
indices must lie inside the extents (a debug build stops otherwise).

1. (2) The indices as a span or an array: C++20's form, which has no `operator[]` of several arguments.
3. The indices themselves, `m[i, j]`, where the compiler has C++23's multidimensional subscript (and, for rank 1,
   `m[i]` in C++20 too).

## Parameters

| Parameter | Description |
|---|---|
| `indices` | one index per dimension |

## Return value

A reference to the element.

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
    int a[6] = {1, 2, 3, 4, 5, 6};
    mdspan<int, dims<2>> m(a, 2, 3);
    m[std::array{0, 1}] = 20;
    std::array<size_t, 2> at = {1, 2};
    println("{} {}", m[std::array{0, 1}], m[std::span<size_t, 2>(at)]);
}
```

Output:

```text
20 6
```

## See also

- [sgcl::mdspan\<T, Extents, LayoutPolicy, AccessorPolicy\>](README.md)
