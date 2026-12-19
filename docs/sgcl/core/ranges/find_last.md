[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::find_last, find_last_if, find_last_if_not

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::forward_iterator I, std::sentinel_for<I> S, class T, class Proj = std::identity>
    constexpr subrange<I> find_last(I first, S last, const T& value, Proj proj = {});                    // (1)
    template<std::ranges::forward_range R, class T, class Proj = std::identity>
    constexpr borrowed_subrange_t<R> find_last(R&& r, const T& value, Proj proj = {});                   // (2)
    template<std::forward_iterator I, std::sentinel_for<I> S, class Proj = std::identity, class Pred>
    constexpr subrange<I> find_last_if(I first, S last, Pred pred, Proj proj = {});                      // (3)
    template<std::ranges::forward_range R, class Proj = std::identity, class Pred>
    constexpr borrowed_subrange_t<R> find_last_if(R&& r, Pred pred, Proj proj = {});                     // (4)
    template<std::forward_iterator I, std::sentinel_for<I> S, class Proj = std::identity, class Pred>
    constexpr subrange<I> find_last_if_not(I first, S last, Pred pred, Proj proj = {});                  // (5)
    template<std::ranges::forward_range R, class Proj = std::identity, class Pred>
    constexpr borrowed_subrange_t<R> find_last_if_not(R&& r, Pred pred, Proj proj = {});                 // (6)
}
```

The last element that matches, as the `subrange` from it to the end; `{last, last}` when none does. The standard's
`std::ranges::find_last` and its two siblings (C++23) when the standard library has them, the library's own
otherwise.

- (1–2) The last element whose projection equals `value`.
- (3–4) The last element whose projection `pred` accepts.
- (5–6) The last element whose projection `pred` rejects.

## How it works

A bidirectional range whose end is an iterator, or a random-access one whose end is a sized sentinel, is walked
from the back and the walk stops at the first match; any other forward range is walked from the front to its end,
the last match remembered.

## Parameters

| Parameter | Description |
|---|---|
| `first`, `last`, `r` | the range |
| `value` | the value looked for |
| `pred` | the predicate of a projected element |
| `proj` | what is tested of each element; the element itself by default |

## Return value

The `subrange` from the match to the end of the range, or an empty `subrange` at the end when nothing matches. For
a temporary range that is not borrowed, `std::ranges::dangling`.

## Complexity

At most one test and one projection per element.

## Exceptions

What the comparison, `pred`, the projection and the iteration throw.

## Notes

A single-pass range is refused at compile time. A container of the library has
[last_index_of](../mixin/container_ops/last_index_of.md) as a member, the position as a number.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {1, 2, 1, 3};
    auto tail = ranges::find_last(v, 1);
    println("{} at {}", tail, tail.begin() - v.begin());
    println("{}", ranges::find_last_if(v, [](int x) { return x < 3; }));
    println("{}", ranges::find_last(v, 9).empty());
}
```

Output:

```text
[1, 3] at 2
[1, 3]
true
```

## See also

- [contains](contains.md): whether there is a match at all
- [sgcl::ranges](README.md)
