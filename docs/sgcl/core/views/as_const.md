[sgcl](../../README.md) › [core](../README.md) › [views](README.md)

# sgcl::views::as_const

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::views {
    template<std::ranges::viewable_range R>
    constexpr auto as_const(R&& r);
}
```

The elements of `r` read only: what reads them gets a const reference. `r | views::as_const` is the same. The
standard's `std::views::as_const` (C++23) when the standard library has it, the library's own otherwise.

What it gives, in order: a range constant already, as it is (`views::all(r)`); an empty view, an empty view of the
const element; a `std::span`, a span of the const element; a `ref_view` of a range constant when const, a `ref_view`
of the const range; an lvalue container constant when const, a `ref_view` of the const container; anything else, a
view whose iterator wraps `r`'s, of the same category, contiguous kept, with the const reference.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range, a container (referred to) or a view (copied) |

## Return value

A view of `r`'s elements whose reference is const; sized, common and borrowed as `r` is.

## Complexity

Constant.

## Exceptions

None beyond what the iteration of `r` throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {1, 2, 3};
    auto read_only = v | views::take(2) | views::as_const;
    println("{}", read_only);
    println("{}", std::is_assignable_v<decltype(*read_only.begin()), int>);
    println("{}", std::ranges::contiguous_range<decltype(read_only)>);
}
```

Output:

```text
[1, 2]
false
true
```

## See also

- [as_rvalue](as_rvalue.md): the elements to be moved out
- [sgcl::views](README.md)
