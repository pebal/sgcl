[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::fold_left

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::input_iterator I, std::sentinel_for<I> S, class T, class F>
    constexpr auto fold_left(I first, S last, T init, F f);                      // (1)
    template<std::ranges::input_range R, class T, class F>
    constexpr auto fold_left(R&& r, T init, F f);                                // (2)
}
```

A value made of the elements from the left: `f(f(f(init, e1), e2), e3)`, `init` itself for an empty range. The
result is of the decayed type `f(init, element)` returns. The standard's `std::ranges::fold_left` (C++23) when the
standard library has the whole fold family, the library's own otherwise.

1. Over `[first, last)`.
2. Over `r`.

## Parameters

| Parameter | Description |
|---|---|
| `first`, `last`, `r` | the range |
| `init` | the value the fold starts with |
| `f` | the function of the value so far and an element; `std::plus<>()` sums |

## Return value

The value: `U(init)` for an empty range, else the last call's result, `U` the decayed type `f` returns.

## Complexity

One call of `f` per element.

## Exceptions

What `f`, the copies of the value and the iteration throw.

## Notes

Over a single-pass range it reads each element once. Unlike `std::accumulate` the type of the result is `f`'s,
not `init`'s: `fold_left(v, 0, std::plus<>())` over doubles gives a double.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {1, 2, 3};
    println("{}", ranges::fold_left(v, 0, std::plus<>()));
    println("{}", ranges::fold_left(v, 10, std::minus<>()));  // ((10 - 1) - 2) - 3
    println("{}", ranges::fold_left(v, string(">"), [](string s, int x) { return string::concat(s, to_string(x)); }));
}
```

Output:

```text
6
4
>123
```

## See also

- [fold_right](fold_right.md): from the right
- [fold_left_first](fold_left_first.md): the first element the initial value
- [fold_left_with_iter](fold_left_with_iter.md): the end reached as well
- [sgcl::ranges](README.md)
