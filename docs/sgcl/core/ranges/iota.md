[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::iota

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::input_or_output_iterator O, std::sentinel_for<O> S, std::weakly_incrementable T>
    constexpr iota_result<O, T> iota(O first, S last, T value);                                       // (1)
    template<std::weakly_incrementable T, std::ranges::output_range<const T&> R>
    constexpr iota_result<borrowed_iterator_t<R>, T> iota(R&& r, T value);                            // (2)
}
```

Writes `value`, `value + 1`, ... into the elements of a range, each one incremented from the one before. The
standard's `std::ranges::iota` (C++23) when the standard library has it, the library's own otherwise.

1. Into `[first, last)`.
2. Into `r`.

## Parameters

| Parameter | Description |
|---|---|
| `first`, `last`, `r` | the range written |
| `value` | the first value |

## Return value

`{out, value}`: `out` the iterator at the end of the range (`std::ranges::dangling` for a temporary range that is
not borrowed), `value` the value after the last one written.

## Complexity

One write and one increment per element.

## Exceptions

What the write, the increment and the iteration throw.

## Notes

`views::iota` makes the values as a view, without a range to write them into; [range](../range/README.md)`(n)` is
the
counted loop of the library.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v(4);
    auto [out, next] = ranges::iota(v, 10);
    println("{} next {}", v, next);
    vector<char> letters(3);
    ranges::iota(letters, 'a');
    println("{}", string(letters.begin(), letters.end()));
}
```

Output:

```text
[10, 11, 12, 13] next 14
abc
```

## See also

- [range](../range/README.md): the integers of a counted loop
- [sgcl::ranges](README.md)
