[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::zip

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    constexpr auto zip();                          // (1)
    template<std::ranges::viewable_range... Rs>
    constexpr auto zip(Rs&&... rs);                // (2)
}
```

A view of the elements of several ranges side by side: element `i` is the tuple of element `i` of each range, and
the view is as long as the shortest range. The standard's `std::views::zip` (C++23) when the standard library has
it, the library's own otherwise.

1. An empty view of empty tuples.
2. The ranges side by side.

The element is a tuple of the ranges' references that assigns through itself, also when it is const: a write of a
tuple writes every range, `std::ranges::sort(views::zip(keys, values))` sorts both by the keys, and `iter_swap` and
`iter_move` act on each range. It converts to a `std::tuple` and to a `pair` of two (so
`views::zip(keys, values) | ranges::to<map>()` makes a map), and `std::get` and structured bindings take it.

## How it works

An iterator is a tuple of the ranges' iterators, each step a step of each. The end is reached when any of them is
at its end; the test compares every range with its end at each step, none skipped, so a single-pass range (a
[generator](../generator/README.md)) among them is asked for its next element even when another range has ended:
zipped with a shorter range it gives one element more than the zip yields, which is dropped.
`views::zip(v, gen | views::take(v.size()))` bounds it first. Nothing is allocated.

## Parameters

| Parameter | Description |
|---|---|
| `rs` | the ranges, containers (referred to) or views (copied) |

## Return value

- (1) `std::ranges::empty_view<std::tuple<>>`.
- (2) A view whose iterator is random access when every range is, else bidirectional when every range is, else
  forward when every range is, else input. Its value type is `tuple<range_value_t<Rs>...>`. It is sized when every
  range is (the least size), common when it has one common range, when not every range is bidirectional and every
  one is common, or when every range is random access and sized; borrowed when every range is.

## Complexity

Constant to make; a step is a step of each range, the end test one comparison per range.

## Exceptions

What the iteration of the ranges throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> ids = {3, 1, 2};
    vector<string> names = {"c", "a", "b"};
    for (auto [id, name] : views::zip(ids, names)) {
        println("{} {}", id, name);
    }

    ranges::sort(views::zip(ids, names));  // sorts both by the ids
    println("{} {}", ids, names);

    vector<double> prices = {9.5, 7.25};
    println("{}", views::zip(names, prices));  // as long as the shorter
    sorted_map<string, double> by_name = views::zip(names, prices) | ranges::to<sorted_map>();
    println("{}", by_name);
}
```

Output:

```text
3 c
1 a
2 b
[1, 2, 3] ["a", "b", "c"]
[("a", 9.5), ("b", 7.25)]
{"a": 9.5, "b": 7.25}
```

## See also

- [zip_transform](zip_transform.md): a function of the elements side by side
- [enumerate](enumerate.md): each element with its index
- [cartesian_product](cartesian_product.md): every combination, not the pairs side by side
- [sgcl::views](README.md)
