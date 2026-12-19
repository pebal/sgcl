[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::zip_transform

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<class F>
    constexpr auto zip_transform(F&& f);                    // (1)
    template<class F, std::ranges::viewable_range... Rs>
    constexpr auto zip_transform(F&& f, Rs&&... rs);        // (2)
}
```

A view of `f` called with the elements of several ranges side by side: element `i` is `f(r1[i], r2[i], ...)`, and
the view is as long as the shortest range. The standard's `std::views::zip_transform` (C++23) when the standard
library has it, the library's own otherwise.

1. An empty view of what `f()` returns.
2. `f` of the ranges side by side, as [zip](zip.md) walks them; `f` is called each time an element is read.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the function, copied into the view; it is called with one element of each range |
| `rs` | the ranges, containers (referred to) or views (copied) |

## Return value

- (1) `std::ranges::empty_view` of the decayed type `f()` returns.
- (2) A view of the category, size and end of `views::zip(rs...)`, whose value type is what `f` returns,
  without reference and const. Its `iterator_category` is that of the ranges when `f` returns a reference, input
  otherwise. It is not borrowed.

## Complexity

Constant to make; reading an element is one call of `f`.

## Exceptions

What `f` and the iteration of the ranges throw.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> a = {1, 2, 3};
    vector<int> b = {10, 20, 30, 40};
    println("{}", views::zip_transform(std::plus<>(), a, b));
    println("{}", ranges::fold_left(views::zip_transform(std::multiplies<>(), a, b), 0, std::plus<>()));
}
```

Output:

```text
[11, 22, 33]
140
```

## See also

- [zip](zip.md): the elements side by side as tuples
- [adjacent_transform](adjacent_transform.md): a function of neighbours in one range
- [sgcl::views](README.md)
