[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::as_rvalue

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<std::ranges::viewable_range R>
    constexpr auto as_rvalue(R&& r);
}
```

The elements of `r` as rvalues, so that what reads them moves them out: `std::move_iterator`s over `r`.
`r | views::as_rvalue` is the same; a range whose elements are rvalues already is given as it is
(`views::all(r)`). The standard's `std::views::as_rvalue` (C++23) when the standard library has it, the library's
own otherwise.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range, a container (referred to) or a view (copied) |

## Return value

A view of the category of `r`, whose reference is the rvalue reference of `r`'s; sized and borrowed as `r` is,
common when `r` is (its end a `move_iterator`, else a `move_sentinel`).

## Complexity

Constant.

## Exceptions

None beyond what the iteration of `r` throws.

## Notes

The way to collect move-only elements: `gen | views::as_rvalue | ranges::to<vector>()` takes the `unique_ptr`s a
[generator](../generator/README.md) or a channel gives. The elements of `r` are left moved from.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>
#include <memory>

using namespace sgcl;

int main() {
    std::vector<std::unique_ptr<int>> owned;
    owned.push_back(std::make_unique<int>(7));
    owned.push_back(std::make_unique<int>(8));
    auto taken = owned | views::as_rvalue | ranges::to<std::vector<std::unique_ptr<int>>>();
    println("{} {} {}", *taken[0], *taken[1], owned[0] == nullptr);

    vector<string> words = {"a", "b"};
    vector<string> moved = words | views::as_rvalue | ranges::to<vector>();
    println("{}", moved);
}
```

Output:

```text
7 8 true
["a", "b"]
```

## See also

- [as_const](as_const.md): the elements read only
- [to](../ranges/to.md): a container made of a range
- [sgcl::views](README.md)
