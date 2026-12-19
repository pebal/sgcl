[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::adjacent, pairwise

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<size_t N, std::ranges::viewable_range R>
    constexpr auto adjacent(R&& r);                      // (1)
    template<std::ranges::viewable_range R>
    constexpr auto pairwise(R&& r);                      // (2)
}
```

A view of every `N` consecutive elements of a forward range, each as a tuple: element `i` is
`(r[i], r[i + 1], ..., r[i + N - 1])`. `r | views::adjacent<N>` and `r | views::pairwise` are the same. The
standard's `std::views::adjacent` and `pairwise` (C++23) when the standard library has them, the library's own
otherwise.

1. The windows of `N`, called as `views::adjacent<N>(r)`; `adjacent<0>` is an empty view of empty tuples.
2. `adjacent<2>`: each element with the next.

The element is a tuple of references into `r` that assigns through itself, as [zip](zip.md)'s.

## How it works

An iterator holds `N` iterators of `r`, one per place of the window, and a step moves each: no element is copied
and nothing is allocated. The end of a common range is made from its end backwards (`N - 1` steps), once per call
of `end()`.

## Parameters

| Parameter | Description |
|---|---|
| `r` | a forward range, a container (referred to) or a view (copied) |

## Return value

A view whose iterator is of the category of `r`'s (forward at least, random access at most), whose value type is
the tuple of `N` values of `r`. Its size is `r`'s less `N - 1`, none when `N` is above the size; it is common when
`r` is, and borrowed when `r` is.

## Complexity

Constant to make, plus `N` steps of `r` for each `begin()` and `end()`; a step is `N` steps of `r`.

## Exceptions

What the iteration of `r` throws.

## Notes

A single-pass range is refused at compile time: a window needs its elements twice.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {1, 2, 3, 4};
    println("{}", v | views::pairwise);
    println("{}", v | views::adjacent<3>);
    println("{}", v | views::adjacent<5>);
    for (auto [a, b] : v | views::pairwise) {
        b += a;  // a running sum, written through
    }
    println("{}", v);
}
```

Output:

```text
[(1, 2), (2, 3), (3, 4)]
[(1, 2, 3), (2, 3, 4)]
[]
[1, 3, 6, 10]
```

## See also

- [adjacent_transform](adjacent_transform.md): a function of each window
- [slide](slide.md): the windows as views of `n` elements, `n` given at run time
- [sgcl::views](README.md)
