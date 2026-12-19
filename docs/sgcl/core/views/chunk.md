[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::chunk

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<std::ranges::viewable_range R>
    constexpr auto chunk(R&& r, range_difference_t<R> n);    // (1)
    constexpr auto chunk(std::integral auto n);              // (2)
}
```

A view of the elements of `r` in consecutive pieces of `n`, the last one shorter when the size is not a multiple of
`n`. The standard's `std::views::chunk` (C++23) when the standard library has it, the library's own otherwise.

1. The pieces of `r`.
2. The closure `r | views::chunk(n)` applies.

## How it works

Over a forward range a piece is a view of its elements (`views::take` of a `subrange`), and an iterator holds the
iterator of `r` at the piece's start and the end of `r`; a step moves `n` elements, stopped at the end, and keeps
how far it fell short, so that a step back from the end lands on the start of the shorter last piece. Over a
single-pass range (a [generator](../generator/README.md)) the view walks `r` itself: a piece is read once, in order,
and moving to
the next piece passes over what the last one left unread; `begin()` may be called once. Nothing is allocated.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range, a container (referred to) or a view (copied) |
| `n` | the size of a piece, above zero |

## Return value

Over a forward range, a view whose iterator is of the category of `r`'s (random access at most), whose elements
are views of up to `n` elements of `r`; sized when `r` is (`ceil(size / n)`), common when `r` is common and sized,
or common and not bidirectional; borrowed when `r` is. Over a single-pass range, an input view whose end is
`std::default_sentinel`, sized when `r` is.

## Complexity

Constant to make; a step is `n` steps of `r`, constant over a random-access one.

## Exceptions

What the iteration of `r` throws.

## Notes

`n` of zero or below is not allowed; a debug build stops there with a message.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {1, 2, 3, 4, 5, 6, 7};
    println("{}", v | views::chunk(3));
    println("{}", v | views::chunk(3) | views::reverse);
    println("{}", (v | views::chunk(3)).size());

    auto squares = []() -> generator<int> {
        for (int i : range(1, 6)) {
            co_yield i * i;
        }
    };
    for (auto piece : squares() | views::chunk(2)) {
        println("{}", ranges::fold_left(piece, 0, std::plus<>()));
    }
}
```

Output:

```text
[[1, 2, 3], [4, 5, 6], [7]]
[[7], [4, 5, 6], [1, 2, 3]]
3
5
25
25
```

## See also

- [slide](slide.md): overlapping windows rather than pieces
- [chunk_by](chunk_by.md): pieces ending where a predicate says
- [stride](stride.md): the first element of each piece
- [sgcl::views](README.md)
