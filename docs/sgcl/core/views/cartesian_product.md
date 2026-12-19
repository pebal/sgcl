[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::cartesian_product

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    constexpr auto cartesian_product();              // (1)
    template<std::ranges::viewable_range... Rs>
    constexpr auto cartesian_product(Rs&&... rs);    // (2)
}
```

A view of every tuple of one element of each range, in the order of nested loops: the last range turns fastest.
The standard's `std::views::cartesian_product` (C++23) when the standard library has it, the library's own
otherwise.

1. One empty tuple (`views::single(tuple<>())`).
2. The products of the ranges; empty when any range is.

The element is a tuple of references into the ranges that assigns through itself, as [zip](zip.md)'s.

## How it works

An iterator is a tuple of the ranges' iterators; a step moves the last one and, at its end, takes it back to its
start and moves the one before, as a counter's digits. A jump by `n` over random-access ranges is computed as a
number in the mixed radix of the sizes, in constant time. Nothing is allocated.

## Parameters

| Parameter | Description |
|---|---|
| `rs` | the ranges: the first an input range, the others forward |

## Return value

- (1) `std::ranges::single_view<std::tuple<>>`.
- (2) A view whose iterator is random access when every range is and every one but the first is sized,
  bidirectional when every range is bidirectional and every one but the first is common or sized random access,
  forward when the first is forward, input otherwise. It is sized when every range is (the product, which must fit
  `size_t`; a debug build stops with a message when it does not), common when the first range is common or sized
  random access. It is not borrowed.

## Complexity

Constant to make; a step is constant, amortized; a jump of a random-access product is constant.

## Exceptions

What the iteration of the ranges throws.

## Notes

Only the first range may be single-pass; the others are walked again for each element of the ones before.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<string> sizes = {"S", "M"};
    vector<string> colors = {"red", "blue", "green"};
    for (auto [size, color] : views::cartesian_product(sizes, colors)) {
        println("{}/{}", size, color);
    }
    auto all = views::cartesian_product(sizes, colors);
    println("{} variants, the fifth {}", all.size(), all[4]);
}
```

Output:

```text
S/red
S/blue
S/green
M/red
M/blue
M/green
6 variants, the fifth ("M", "blue")
```

## See also

- [zip](zip.md): the elements side by side, not every combination
- [sgcl::views](README.md)
