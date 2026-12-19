[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::contains_subrange

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::forward_iterator I1, std::sentinel_for<I1> S1, std::forward_iterator I2, std::sentinel_for<I2> S2,
             class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
    constexpr bool contains_subrange(I1 first1, S1 last1, I2 first2, S2 last2,
                                     Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {});                               // (1)
    template<std::ranges::forward_range R1, std::ranges::forward_range R2,
             class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
    constexpr bool contains_subrange(R1&& r1, R2&& r2,
                                     Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {});                               // (2)
}
```

Whether the second range occurs in the first as consecutive elements, compared by `pred` of the projections: an
empty second range always does, else `ranges::search` finds it. The standard's `std::ranges::contains_subrange`
(C++23) when the standard library has it, the library's own otherwise.

1. Over `[first1, last1)` and `[first2, last2)`.
2. Over `r1` and `r2`.

## Parameters

| Parameter | Description |
|---|---|
| `first1`, `last1`, `r1` | the range searched |
| `first2`, `last2`, `r2` | the range looked for |
| `pred` | the comparison of two elements; `==` by default |
| `proj1`, `proj2` | what is compared of the elements of each range |

## Return value

`true` when the second range is empty or occurs in the first, else `false`.

## Complexity

At most `N * M` comparisons, `N` and `M` the sizes, as `ranges::search`.

## Exceptions

What `pred`, the projections and the iteration throw.

## Notes

Both ranges must be forward ranges: a single-pass range is refused at compile time.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {1, 2, 3, 4};
    println("{} {}", ranges::contains_subrange(v, vector<int>{2, 3}), ranges::contains_subrange(v, vector<int>{3, 2}));
    println("{}", ranges::contains_subrange(v, vector<int>()));
}
```

Output:

```text
true false
true
```

## See also

- [contains](contains.md): one element
- [starts_with](starts_with.md), [ends_with](ends_with.md): the sequence at one end
- [sgcl::ranges](README.md)
