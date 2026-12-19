[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::fold_left_first_with_iter

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::input_iterator I, std::sentinel_for<I> S, class F>
    constexpr fold_left_first_with_iter_result<I, optional<U>> fold_left_first_with_iter(I first, S last, F f);    // (1)
    template<std::ranges::input_range R, class F>
    constexpr fold_left_first_with_iter_result<borrowed_iterator_t<R>, optional<U>>
        fold_left_first_with_iter(R&& r, F f);                                                                     // (2)
}
```

[fold_left_first](fold_left_first.md), and the iterator where the walk stopped. `U` is the decayed type `f` returns.
The standard's `std::ranges::fold_left_first_with_iter` (C++23) when the standard library has the whole fold family,
the library's own otherwise.

1. Over `[first, last)`.
2. Over `r`.

## Parameters

| Parameter | Description |
|---|---|
| `first`, `last`, `r` | the range |
| `f` | the function of the value so far and an element |

## Return value

`{in, value}`: `in` the iterator at the end of the walk (`std::ranges::dangling` for a temporary range that is not
borrowed), `value` an [optional](../aliases.md) of the fold's value, `nullopt` for an empty range.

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
    vector<int> v = {5, 6, 7};
    auto [in, product] = ranges::fold_left_first_with_iter(v, std::multiplies<>());
    println("{} {}", *product, in == v.end());
}
```

Output:

```text
210 true
```

## See also

- [fold_left_with_iter](fold_left_with_iter.md): with an initial value of its own
- [sgcl::ranges](README.md)
