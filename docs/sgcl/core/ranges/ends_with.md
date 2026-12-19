[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::ends_with

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::input_iterator I1, std::sentinel_for<I1> S1, std::input_iterator I2, std::sentinel_for<I2> S2,
             class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
    constexpr bool ends_with(I1 first1, S1 last1, I2 first2, S2 last2,
                             Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {});                                   // (1)
    template<std::ranges::input_range R1, std::ranges::input_range R2,
             class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
    constexpr bool ends_with(R1&& r1, R2&& r2,
                             Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {});                                   // (2)
}
```

Whether the first range ends with the elements of the second, compared by `pred` of the projections. The standard's
`std::ranges::ends_with` (C++23) when the standard library has it, the library's own otherwise.

1. Over `[first1, last1)` and `[first2, last2)`; each side forward, or a sized sentinel.
2. Over `r1` and `r2`; each forward or sized.

## How it works

The two lengths are taken once (the sizes, or a walk of each range); a second range longer than the first gives
`false` at once, else the first range is entered at its length less the second's and the tails compared.

## Parameters

| Parameter | Description |
|---|---|
| `first1`, `last1`, `r1` | the range tested |
| `first2`, `last2`, `r2` | the suffix |
| `pred` | the comparison of two elements; `==` by default |
| `proj1`, `proj2` | what is compared of the elements of each range |

## Return value

`true` when the second range is empty or a suffix of the first, else `false`.

## Complexity

The lengths (constant for sized ranges, linear otherwise), plus at most as many comparisons as the second range has
elements.

## Exceptions

What `pred`, the projections and the iteration throw.

## Notes

A side neither forward nor sized (a [generator](../generator/README.md)) is refused at compile time: its length
cannot be known
without consuming it.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>
#include <forward_list>

using namespace sgcl;

int main() {
    std::forward_list<int> f = {1, 2, 3};
    println("{} {}", ranges::ends_with(f, vector<int>{2, 3}), ranges::ends_with(f, vector<int>{1, 3}));
    println("{}", ranges::ends_with(vector<int>{3}, vector<int>{2, 3}));
}
```

Output:

```text
true false
false
```

## See also

- [starts_with](starts_with.md): the other end
- [sgcl::ranges](README.md)
