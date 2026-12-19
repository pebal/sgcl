[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::contains

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<std::input_iterator I, std::sentinel_for<I> S, class T, class Proj = std::identity>
    constexpr bool contains(I first, S last, const T& value, Proj proj = {});                       // (1)
    template<std::ranges::input_range R, class T, class Proj = std::identity>
    constexpr bool contains(R&& r, const T& value, Proj proj = {});                                 // (2)
}
```

Whether an element of the range, projected by `proj`, equals `value`: `ranges::find(...) != last`. The standard's
`std::ranges::contains` (C++23) when the standard library has it, the library's own otherwise.

1. Over `[first, last)`.
2. Over `r`.

## Parameters

| Parameter | Description |
|---|---|
| `first`, `last` | the range |
| `r` | the range |
| `value` | the value looked for |
| `proj` | what is compared of each element; the element itself by default |

## Return value

`true` when an element equals `value`, else `false`; `false` for an empty range.

## Complexity

At most one comparison and one projection per element; it stops at the first match.

## Exceptions

What the comparison, the projection and the iteration throw.

## Notes

A container of the library has `contains` as a member ([container_ops::contains](../mixin/container_ops/contains.md); a
map's and a
set's by the key). Over a single-pass range it reads up to the match.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    string name;
    int age;
};

int main() {
    vector<int> v = {3, 1, 4};
    println("{} {}", ranges::contains(v, 4), ranges::contains(v, 5));

    vector<user> users = {{"ann", 31}, {"bob", 25}};
    println("{}", ranges::contains(users, 25, &user::age));
    println("{}", ranges::contains(views::iota(0) | views::take(10), 9));
}
```

Output:

```text
true false
true
true
```

## See also

- [contains_subrange](contains_subrange.md): a sequence of elements rather than one
- [find_last](find_last.md): where the last match is
- [sgcl::ranges](README.md)
