[sgcl](../../README.md) › [core](../README.md) › [ranges](README.md)

# sgcl::ranges::to

```cpp
#include <sgcl/core/ranges.h>   // not in <sgcl/core.h>

namespace sgcl::ranges {
    template<class C, std::ranges::input_range R, class... Args>
    constexpr C to(R&& r, Args&&... args);                                             // (1)
    template<template<class...> class C, std::ranges::input_range R, class... Args>
    constexpr auto to(R&& r, Args&&... args);                                          // (2)
    template<class C, class... Args>
    constexpr auto to(Args&&... args);                                                 // (3)
    template<template<class...> class C, class... Args>
    constexpr auto to(Args&&... args);                                                 // (4)
}
```

A container made of the elements of a range. The standard's `std::ranges::to` (C++23) when the standard library has
it, the library's own otherwise, which accepts exactly what the standard's does.

1. A `C` made of `r`, `args` passed on to its constructor (a bucket count, a comparison). `C` is a class that is
   not a view.
2. The same, the arguments of the template `C` deduced from `r`: `to<vector>(r)` is a `vector<range_value_t<R>>`,
   `to<map>(r)` of a range of pairs or tuples a `map` of their two types.
3. (4) The closures of (1) and (2): `r | ranges::to<C>(args...)`; the arguments are copied into the closure.

## How it works

The first of four ways that `C` allows makes it, as the C++23 wording orders them: `C(r, args...)`, the range
constructor of the containers of concurrent; `C(from_range, r, args...)`, the one range constructor of every
container of core and of immutable and of a string; `C(begin, end, args...)` for a common
range of a C++17 input iterator; or `C(args...)` and the elements appended one by one (`emplace_back`, `push_back`,
`emplace` or `insert` at the end), with one `reserve` of the size when the range is sized and `C` has it. A range
whose elements are ranges and do not convert to `C`'s elements makes each element by `to` itself (a
`vector<vector<int>>` of a range of lists).

The containers of the library take a sized range in one allocation, a range of another kind by appending; a map
takes a range of pairs or of tuples of two (`views::zip(keys, values)`, `views::enumerate(names)`).

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range of the elements |
| `args` | the other arguments of the container's constructor |

## Return value

- (1–2) The container.
- (3–4) A closure that `r | ` applies.

## Complexity

Linear in the size of `r`, plus what the container's insertions cost (a hash map's hashing, a tree's comparisons).

## Exceptions

What the container's constructor and the construction of the elements throw.

## Notes

`to<std::vector<tracked_ptr<T>>>()` compiles and puts tracked pointers in memory the collector never reads; the
library's `vector` is the form ([the rules](README.md#the-rules)). Move-only elements are taken through
[as_rvalue](../views/as_rvalue.md).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>
#include <list>

using namespace sgcl;

int main() {
    auto even = [](int x) { return x % 2 == 0; };
    vector<int> evens = views::iota(1, 10) | views::filter(even) | ranges::to<vector>();
    println("{}", evens);

    vector<string> names = {"bob", "ann"};
    auto length = [](const string& s) { return s.size(); };
    auto lengths = views::zip(names, names | views::transform(length)) | ranges::to<sorted_map>();
    println("{}", lengths);

    std::list<std::list<int>> nested = {{1, 2}, {3}};
    println("{}", nested | ranges::to<vector<vector<int>>>());

    using descending = sorted_set<int, std::greater<int>>;
    descending down = ranges::to<descending>(evens, std::greater<int>());
    println("{}", down);
}
```

Output:

```text
[2, 4, 6, 8]
{"ann": 3, "bob": 3}
[[1, 2], [3]]
{8, 6, 4, 2}
```

## See also

- [sgcl::views](../views/README.md): the views a container is made of
- [vector](../vector/vector.md): the constructor from a range that `to` calls
- [sgcl::ranges](README.md)
