[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::slide

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<std::ranges::viewable_range R>
    constexpr auto slide(R&& r, range_difference_t<R> n);    // (1)
    constexpr auto slide(std::integral auto n);              // (2)
}
```

A view of every window of `n` consecutive elements of a forward range: element `i` is the `n` elements from `r[i]`
on, and there are `size - n + 1` of them, none when `n` is above the size. The standard's `std::views::slide`
(C++23) when the standard library has it, the library's own otherwise.

1. The windows of `r`.
2. The closure `r | views::slide(n)` applies.

## How it works

A window is `views::counted` of its first element and `n`: a `span` over contiguous elements, a `subrange`
otherwise, never a copy. When the range is neither random access and sized nor bidirectional and common, the view
finds the end of the first window once, at the first `begin()`, and keeps it; a bidirectional common range has the
start of its last window found once, at the first `end()`. Nothing is allocated.

## Parameters

| Parameter | Description |
|---|---|
| `r` | a forward range, a container (referred to) or a view (copied) |
| `n` | the size of a window, above zero |

## Return value

A view whose iterator is of the category of `r`'s (forward at least, random access at most); sized when `r` is,
common when `r` is, borrowed when `r` is.

## Complexity

Constant to make, plus at most the walk to the first or the last window once; a step is a step of `r`.

## Exceptions

What the iteration of `r` throws.

## Notes

A single-pass range is refused at compile time. `n` of zero or below is not allowed; a debug build stops there with
a message.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {1, 2, 3, 4, 5};
    println("{}", v | views::slide(3));
    for (auto window : v | views::slide(2)) {
        println("{} items from {}", window.size(), window.front());
    }
    println("{}", (v | views::slide(9)).size());
}
```

Output:

```text
[[1, 2, 3], [2, 3, 4], [3, 4, 5]]
2 items from 1
2 items from 2
2 items from 3
2 items from 4
0
```

## See also

- [adjacent, pairwise](adjacent.md): windows of a size known at compile time, as tuples
- [chunk](chunk.md): pieces that do not overlap
- [sgcl::views](README.md)
