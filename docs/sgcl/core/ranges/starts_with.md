[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::starts_with

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::input_iterator I1, std::sentinel_for<I1> S1, std::input_iterator I2, std::sentinel_for<I2> S2,
             class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
    constexpr bool starts_with(I1 first1, S1 last1, I2 first2, S2 last2,
                               Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {});                                 // (1)
    template<std::ranges::input_range R1, std::ranges::input_range R2,
             class Pred = std::ranges::equal_to, class Proj1 = std::identity, class Proj2 = std::identity>
    constexpr bool starts_with(R1&& r1, R2&& r2,
                               Pred pred = {}, Proj1 proj1 = {}, Proj2 proj2 = {});                                 // (2)
}
```

Whether the first range begins with the elements of the second, compared by `pred` of the projections: the
`ranges::mismatch` of the two reaches the end of the second. The standard's `std::ranges::starts_with` (C++23) when
the standard library has it, the library's own otherwise.

1. Over `[first1, last1)` and `[first2, last2)`.
2. Over `r1` and `r2`.

## Parameters

| Parameter | Description |
|---|---|
| `first1`, `last1`, `r1` | the range tested |
| `first2`, `last2`, `r2` | the prefix |
| `pred` | the comparison of two elements; `==` by default |
| `proj1`, `proj2` | what is compared of the elements of each range |

## Return value

`true` when the second range is empty or a prefix of the first, else `false`.

## Complexity

At most as many comparisons as the shorter range has elements; it stops at the first difference.

## Exceptions

What `pred`, the projections and the iteration throw.

## Notes

Over a single-pass range it reads only as far as the prefix. A string of the library has
[starts_with](../mixin/text/starts_with.md) as a member.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {1, 2, 3};
    println("{} {}", ranges::starts_with(v, vector<int>{1, 2}), ranges::starts_with(v, vector<int>{2}));
    println("{}", ranges::starts_with(views::iota(0), views::iota(0, 3)));
}
```

Output:

```text
true false
true
```

## See also

- [ends_with](ends_with.md): the other end
- [sgcl::ranges](README.md)
