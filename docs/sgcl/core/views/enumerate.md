[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::enumerate

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<std::ranges::viewable_range R>
    constexpr auto enumerate(R&& r);
}
```

A view of the elements of `r`, each with its index: element `i` is the tuple `(i, r[i])`, the index of the range's
difference type and the element as the range gives it, a reference that writes through. `r | views::enumerate` is
the same. The standard's `std::views::enumerate` (C++23) when the standard library has it, the library's own
otherwise.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range, a container (referred to) or a view (copied) |

## Return value

A view whose iterator is of the category of `r`'s (random access at most), whose value type is
`tuple<range_difference_t<R>, range_value_t<R>>` and whose reference is a tuple of the index and the element's
reference: C++23's `std::tuple` when the standard's view is taken, else the library's tuple of [zip](zip.md), which
has
C++23's common reference with the value type also under C++20 (a range of `const` elements, a range of move-only
ones), converts to a `std::tuple` and a `pair`, and takes `std::get` and structured bindings. It is sized when `r`
is, common when `r` is common and sized,
const-iterable when `r` is, and borrowed when `r` is (an iterator into the view of a temporary `span` does not
dangle). An iterator's `index()` gives the index alone and `base()` the iterator of `r`.

## Complexity

Constant to make; each step is a step of `r` and an increment of the index.

## Exceptions

What the iteration of `r` throws.

## Notes

Over a single-pass range (a [generator](../generator/README.md)) the view is single-pass too. Two iterators compare
by their
indices alone.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<string> names = {"ann", "bob", "eve"};
    for (auto [i, name] : views::enumerate(names)) {
        println("{}: {}", i, name);
    }
    println("{}", names | views::enumerate | views::reverse | views::take(2));

    vector<int> v = {10, 20, 30};
    for (auto [i, x] : v | views::enumerate) {
        x += int(i);  // the element, written through
    }
    println("{}", v);
}
```

Output:

```text
0: ann
1: bob
2: eve
[(2, "eve"), (1, "bob")]
[10, 21, 32]
```

## See also

- [zip](zip.md): the elements of several ranges side by side
- [range](../range/README.md): `range(n)`, the indices alone
- [sgcl::views](README.md)
