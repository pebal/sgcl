[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::fold_right_last

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::bidirectional_iterator I, std::sentinel_for<I> S, class F>
    constexpr auto fold_right_last(I first, S last, F f);                       // (1)
    template<std::ranges::bidirectional_range R, class F>
    constexpr auto fold_right_last(R&& r, F f);                                 // (2)
}
```

[fold_right](fold_right.md) with the last element as the initial value: `f(e1, f(e2, e3))`, and nothing for an empty
range. The standard's `std::ranges::fold_right_last` (C++23) when the standard library has the whole fold family,
the library's own otherwise.

1. Over `[first, last)`.
2. Over `r`.

## Parameters

| Parameter | Description |
|---|---|
| `first`, `last`, `r` | a bidirectional range |
| `f` | the function of an element and the value so far |

## Return value

An [optional](../aliases.md) of the value: `nullopt` for an empty range, the last element for a range of one.

## Complexity

One call of `f` per element but the last, plus a walk to the end when the end is not an iterator.

## Exceptions

What `f`, the copies of the value and the iteration throw.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {1, 2, 3};
    println("{}", *ranges::fold_right_last(v, std::minus<>()));  // 1 - (2 - 3)
    println("{}", ranges::fold_right_last(vector<int>(), std::minus<>()).has_value());
}
```

Output:

```text
2
false
```

## See also

- [fold_right](fold_right.md): with an initial value of its own
- [fold_left_first](fold_left_first.md): from the left, the first element the initial value
- [sgcl::ranges](README.md)
