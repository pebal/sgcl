[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::fold_right

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::bidirectional_iterator I, std::sentinel_for<I> S, class T, class F>
    constexpr auto fold_right(I first, S last, T init, F f);                             // (1)
    template<std::ranges::bidirectional_range R, class T, class F>
    constexpr auto fold_right(R&& r, T init, F f);                                       // (2)
}
```

A value made of the elements from the right: `f(e1, f(e2, f(e3, init)))`, `init` itself for an empty range; `f`
takes an element first and the value so far second. The standard's `std::ranges::fold_right` (C++23) when the
standard library has the whole fold family, the library's own otherwise.

1. Over `[first, last)`.
2. Over `r`.

## Parameters

| Parameter | Description |
|---|---|
| `first`, `last`, `r` | a bidirectional range |
| `init` | the value the fold starts with, at the right end |
| `f` | the function of an element and the value so far |

## Return value

The value, of the decayed type `f` returns.

## Complexity

One call of `f` per element, plus a walk to the end when the end is not an iterator.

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
    println("{}", ranges::fold_right(v, 0, std::minus<>()));  // 1 - (2 - (3 - 0))
    println("{}", ranges::fold_right(v, string("."), [](int x, string s) { return string::concat(to_string(x), s); }));
}
```

Output:

```text
2
123.
```

## See also

- [fold_left](fold_left.md): from the left
- [fold_right_last](fold_right_last.md): the last element the initial value
- [sgcl::ranges](README.md)
