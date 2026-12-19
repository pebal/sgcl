[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::fold_left_first

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::input_iterator I, std::sentinel_for<I> S, class F>
    constexpr auto fold_left_first(I first, S last, F f);               // (1)
    template<std::ranges::input_range R, class F>
    constexpr auto fold_left_first(R&& r, F f);                         // (2)
}
```

[fold_left](fold_left.md) with the first element as the initial value: `f(f(e1, e2), e3)`, and nothing for an empty
range. The standard's `std::ranges::fold_left_first` (C++23) when the standard library has the whole fold family,
the library's own otherwise.

1. Over `[first, last)`.
2. Over `r`.

## Parameters

| Parameter | Description |
|---|---|
| `first`, `last`, `r` | the range |
| `f` | the function of the value so far and an element |

## Return value

An [optional](../aliases.md) of the value: `nullopt` for an empty range, the first element for a range of one.

## Complexity

One call of `f` per element but the first.

## Exceptions

What `f`, the copies of the value and the iteration throw.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {4, 9, 2};
    println("{}", *ranges::fold_left_first(v, [](int a, int b) { return a > b ? a : b; }));
    println("{}", ranges::fold_left_first(vector<int>(), std::plus<>()).has_value());
}
```

Output:

```text
9
false
```

## See also

- [fold_left](fold_left.md): with an initial value of its own
- [fold_right_last](fold_right_last.md): from the right, the last element the initial value
- [sgcl::ranges](README.md)
