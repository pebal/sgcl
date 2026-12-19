[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::adjacent_transform, pairwise_transform

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<size_t N, std::ranges::viewable_range R, class F>
    constexpr auto adjacent_transform(R&& r, F&& f);              // (1)
    template<std::ranges::viewable_range R, class F>
    constexpr auto pairwise_transform(R&& r, F&& f);              // (2)
}
```

A view of `f` called with every `N` consecutive elements of a forward range: element `i` is
`f(r[i], ..., r[i + N - 1])`. `r | views::adjacent_transform<N>(f)` and `r | views::pairwise_transform(f)` are the
same. The standard's (C++23) when the standard library has them, the library's own otherwise.

1. `f` of each window of `N`, called as `views::adjacent_transform<N>(r, f)`; with `N` of 0 an empty view of what `f()` returns.
2. `adjacent_transform<2>`: `f` of each element and the next.

## Parameters

| Parameter | Description |
|---|---|
| `r` | a forward range, a container (referred to) or a view (copied) |
| `f` | the function, copied into the view; it is called with `N` elements |

## Return value

A view of the category, size and end of `r | views::adjacent<N>`, whose value type is what `f` returns, without
reference and const. Its `iterator_category` is that of `r` when `f` returns a reference, input otherwise. It is not
borrowed.

## Complexity

Constant to make; reading an element is one call of `f`.

## Exceptions

What `f` and the iteration of `r` throw.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> readings = {10, 13, 13, 20};
    println("{}", readings | views::pairwise_transform([](int a, int b) { return b - a; }));
    println("{}", readings | views::adjacent_transform<3>([](int a, int b, int c) { return (a + b + c) / 3; }));
}
```

Output:

```text
[3, 0, 7]
[12, 15]
```

## See also

- [adjacent, pairwise](adjacent.md): the windows as tuples
- [zip_transform](zip_transform.md): a function of several ranges side by side
- [sgcl::views](README.md)
