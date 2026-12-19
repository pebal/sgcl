[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::join_with

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<std::ranges::viewable_range R, class Pattern>
    constexpr auto join_with(R&& r, Pattern&& pattern);       // (1)
    template<class Pattern>
    constexpr auto join_with(Pattern&& pattern);              // (2)
}
```

A view of the inner ranges of `r` one after another, the elements of `pattern` between each two: `r` is a range of
ranges (strings, vectors) and `pattern` a range of elements of the same kind or one element. The standard's
`std::views::join_with` (C++23) when the standard library has it, the library's own otherwise.

1. The inner ranges of `r` joined with `pattern`.
2. The closure `r | views::join_with(pattern)` applies.

## How it works

An iterator holds the iterator of `r`, one into the current inner range and one into the pattern, side by side,
with a mark of which one is current; a step moves the current one and passes over the empty inner ranges and the
ends of the pattern. An inner range given by value (a `string` a `transform` makes) is kept in the view while it
is walked, and over a single-pass `r` the view keeps its iterator. Nothing else is allocated; a `string` made of
the view is ([to](../ranges/to.md)): `string::join` is the one-call form when the parts are text.

## Parameters

| Parameter | Description |
|---|---|
| `r` | a range of ranges, a container (referred to) or a view (copied) |
| `pattern` | a forward range of the elements, or one element (a `views::single` of it) |

## Return value

A view whose iterator is bidirectional when `r`, its inner ranges and the pattern are bidirectional and the inner
ranges and the pattern common, forward when `r` and the inner ranges are forward and given by reference, input
otherwise. It is common when `r` and its inner ranges are forward and common and given by reference. It is not
sized and not borrowed.

## Complexity

Constant to make; a step is constant, plus the empty inner ranges it passes.

## Exceptions

What the iteration of `r`, of its inner ranges and of the pattern throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<string> words = {"to", "", "be"};
    println("{}", words | views::join_with(',') | ranges::to<string>());
    println("{}", words | views::join_with(string(" - ")) | ranges::to<string>());

    vector<vector<int>> rows = {{1, 2}, {3}};
    println("{}", rows | views::join_with(vector<int>{0, 0}));
}
```

Output:

```text
to,,be
to -  - be
[1, 2, 0, 0, 3]
```

## See also

- [join](../string/join.md): one string of text parts and a separator, in one call
- [chunk](chunk.md): the pieces a joined range was cut into
- [sgcl::views](README.md)
