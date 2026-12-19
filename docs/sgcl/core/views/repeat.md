[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::repeat

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<class T>
    constexpr auto repeat(T&& value);                   // (1)
    template<class T, class Bound>
    constexpr auto repeat(T&& value, Bound&& bound);    // (2)
}
```

A view of one value given again and again. The standard's `std::views::repeat` (C++23) when the standard library
has it, the library's own otherwise.

1. Without end: `views::repeat(x) | views::take(n)` bounds it.
2. `bound` times.

## How it works

The view holds the value, copied or moved in once; every element is a const reference to it, so a `string`
repeated a million times is one string. An iterator is a pointer to the value and a count. Nothing is allocated
beyond what the value's copy takes.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value, copied or moved into the view |
| `bound` | how many times, an integer not below zero |

## Return value

A random-access view whose reference is `const T&`; with a bound it is sized and common, without one its end is
`std::unreachable_sentinel`. It is not borrowed.

## Complexity

Constant.

## Exceptions

What the copy or the move of `value` throws.

## Notes

A negative bound is not allowed; a debug build stops there with a message. Under C++20, `views::take` and
`views::drop` of an unbounded `repeat` give the standard's `take_view` and `drop_view` (the C++23 standard gives a
bounded `repeat` for them): the same elements, another type.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", views::repeat(0, 4));
    println("{}", views::repeat(string("ab")) | views::take(3));
    vector<string> grid = views::repeat(string("...."), 2) | ranges::to<vector>();
    println("{}", grid);
}
```

Output:

```text
[0, 0, 0, 0]
["ab", "ab", "ab"]
["....", "...."]
```

## See also

- [vector](../vector/vector.md): `vector(count, value)`, the copies made at once
- [sgcl::views](README.md)
