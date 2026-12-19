[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::stride

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<std::ranges::viewable_range R>
    constexpr auto stride(R&& r, range_difference_t<R> n);    // (1)
    constexpr auto stride(std::integral auto n);              // (2)
}
```

A view of every `n`-th element of `r`, from the first: `r[0], r[n], r[2n], ...`. The standard's
`std::views::stride` (C++23) when the standard library has it, the library's own otherwise.

1. Every `n`-th element of `r`.
2. The closure `r | views::stride(n)` applies.

## How it works

An iterator holds the iterator of `r` and its end; a step moves `n` elements, stopped at the end, and keeps how far
it fell short, so that a step back from the end lands on the last element given. Over a single-pass range (a
[generator](../generator/README.md)) a step receives the `n - 1` elements between and drops them. Nothing is
allocated.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range, a container (referred to) or a view (copied) |
| `n` | the stride, above zero |

## Return value

A view whose iterator is of the category of `r`'s (random access at most), whose elements are `r`'s; sized when `r`
is (`ceil(size / n)`), common when `r` is common and either sized or not bidirectional; borrowed when `r` is.

## Complexity

Constant to make; a step is `n` steps of `r`, constant over a random-access one.

## Exceptions

What the iteration of `r` throws.

## Notes

`n` of zero or below is not allowed; a debug build stops there with a message.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {0, 1, 2, 3, 4, 5, 6};
    println("{}", v | views::stride(3));
    println("{}", v | views::stride(3) | views::reverse);
    println("{}", views::iota(0, 100) | views::stride(25));
}
```

Output:

```text
[0, 3, 6]
[6, 3, 0]
[0, 25, 50, 75]
```

## See also

- [chunk](chunk.md): the pieces the stride steps over
- [range](../range/README.md): `range(first, last)` of the integers
- [sgcl::views](README.md)
