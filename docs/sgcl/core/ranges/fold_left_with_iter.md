[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::fold_left_with_iter

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::input_iterator I, std::sentinel_for<I> S, class T, class F>
    constexpr fold_left_with_iter_result<I, U> fold_left_with_iter(I first, S last, T init, F f);    // (1)
    template<std::ranges::input_range R, class T, class F>
    constexpr fold_left_with_iter_result<borrowed_iterator_t<R>, U>
        fold_left_with_iter(R&& r, T init, F f);                                                     // (2)
}
```

[fold_left](fold_left.md), and the iterator where the walk stopped: the end of the range as an iterator, which a
range
whose end is a sentinel does not give otherwise. `U` is the decayed type `f` returns. The standard's
`std::ranges::fold_left_with_iter` (C++23) when the standard library has the whole fold family, the library's own
otherwise.

1. Over `[first, last)`.
2. Over `r`.

## Parameters

| Parameter | Description |
|---|---|
| `first`, `last`, `r` | the range |
| `init` | the value the fold starts with |
| `f` | the function of the value so far and an element |

## Return value

`{in, value}`: `in` the iterator at the end of the walk (`std::ranges::dangling` for a temporary range that is not
borrowed), `value` the fold's value.

## Complexity

One call of `f` per element.

## Exceptions

What `f`, the copies of the value and the iteration throw.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {5, 6, 7};
    auto [in, sum] = ranges::fold_left_with_iter(v, 0, std::plus<>());
    println("{} {}", sum, in == v.end());
}
```

Output:

```text
18 true
```

## See also

- [fold_left](fold_left.md): the value alone
- [fold_left_first_with_iter](fold_left_first_with_iter.md): the first element the initial value
- [sgcl::ranges](README.md)
