[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::chunk_by

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<std::ranges::viewable_range R, class Pred>
    constexpr auto chunk_by(R&& r, Pred&& pred);           // (1)
    template<class Pred>
    constexpr auto chunk_by(Pred&& pred);                  // (2)
}
```

A view of a forward range in runs: a run goes on while `pred(previous, next)` is true for each two neighbours and
ends where it is false. With `std::ranges::equal_to` the runs are the groups of equal neighbours, with
`std::ranges::less` the ascending runs. The standard's `std::views::chunk_by` (C++23) when the standard library has
it, the library's own otherwise.

1. The runs of `r`.
2. The closure `r | views::chunk_by(pred)` applies.

## How it works

A run is a `subrange` of `r`. An iterator holds the start of its run and of the next, found by a search for the
first two neighbours `pred` breaks between; a step back searches the elements before it, from the back. The view
finds the end of the first run once, at the first `begin()`, and keeps it. Nothing is allocated.

## Parameters

| Parameter | Description |
|---|---|
| `r` | a forward range, a container (referred to) or a view (copied) |
| `pred` | the predicate of two neighbours, copied into the view |

## Return value

A view whose iterator is bidirectional when `r` is, forward otherwise, whose elements are `subrange`s of `r`;
common when `r` is. It is not sized, not borrowed, and not const-iterable (its `begin()` keeps what it found).

## Complexity

Constant to make; a step is linear in the run it passes, each element compared once.

## Exceptions

What `pred` and the iteration of `r` throw.

## Notes

A single-pass range is refused at compile time.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {1, 1, 2, 3, 3, 3, 1};
    using runs = vector<vector<int>>;  // a chunk_by view is not const: printed as a vector
    println("{}", v | views::chunk_by(std::ranges::equal_to()) | ranges::to<runs>());
    println("{}", v | views::chunk_by(std::ranges::less()) | ranges::to<runs>());
    for (auto run : v | views::chunk_by(std::ranges::equal_to())) {
        println("{} x {}", run.front(), run.size());
    }
}
```

Output:

```text
[[1, 1], [2], [3, 3, 3], [1]]
[[1], [1, 2, 3], [3], [3], [1]]
1 x 2
2 x 1
3 x 3
1 x 1
```

## See also

- [chunk](chunk.md): pieces of a fixed size
- [split](../string/split.md): the pieces of a string between separators
- [sgcl::views](README.md)
