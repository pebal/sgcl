[sgcl](../../README.md) › [core](../README.md) › views

# sgcl::views

```cpp
#include <sgcl/core/ranges.h>   // namespace sgcl::views; not in <sgcl/core.h>
```

The views of the standard library and the fourteen that C++23 adds, under one name, for a library that is
C++20. `sgcl::views` holds every view of `std::views` (`filter`, `transform`, `take`, `iota`, `reverse`, ...) and
declares the C++23 ones beside them: `enumerate`, `zip`, `zip_transform`, `adjacent`, `pairwise`,
`adjacent_transform`, `pairwise_transform`, `chunk`, `slide`, `chunk_by`, `stride`, `join_with`,
`cartesian_product`, `repeat`, `as_const`, `as_rvalue`. Under `using namespace sgcl;` a program writes
`views::filter` and `views::enumerate` alike, and `ranges::views` is the same namespace.

Each C++23 view is the standard library's own when the standard library of the build has it, as its feature-test
macro (`__cpp_lib_ranges_zip`, ...) says, and the library's own, written from the C++23 wording, when it does not:
the same name, the same elements and the same properties under `-std=c++20` and `-std=c++23`, so a program moves
from one standard to the other without a change. Which one a build gets is not the program's concern. The own
views compose with the standard's in both orders, with a range or without one
(`views::filter(f) | views::enumerate | views::stride(2)`), and are `constexpr`.

The views are template types of the library's `detail` and the standard's; a program never names one, it calls the
adaptor and keeps the result in `auto`.

## The rules

- A view refers to its range, which outlives it, as with every view of the standard. A view made of an rvalue
  container owns the container (`views::enumerate(vector{1, 2})`), and `repeat` of a `string` holds the string: a
  view that holds a tracked word lives where a handle may, on a stack or in a managed object.
- The views that the wording builds over a forward range (`adjacent`, `pairwise`, `slide`, `chunk_by`, every range
  of `cartesian_product` but the first) refuse a single-pass range at compile time: a
  [generator](../generator/README.md), a channel, an `istream`. `ranges::to<vector>()` first makes one of it.
- Over a single-pass range a view reads each element once, in order: `stride(k)` receives the `k - 1` elements
  between two it gives and drops them; `chunk(n)` passes over what a chunk left unread; `zip` compares every one
  of its ranges with its end at each step, so a generator zipped with a shorter range is asked for one element more
  than the zip gives: `views::zip(v, gen | views::take(v.size()))` bounds it first.
- A size of zero or below for `chunk`, `slide` and `stride`, and a negative bound of `repeat`, are not allowed,
  as in the standard; a debug build stops at them with a message.
- `views::zip`, `adjacent` and `cartesian_product` give their elements as a tuple of references that assigns
  through itself (C++23's `std::tuple` does; C++20's does not), so `ranges::sort(views::zip(keys, values))` sorts
  both ranges. It converts to a `std::tuple` and to a `pair`, and `std::get` and structured bindings take it.

## Views of C++23

| View | Header | Description |
|---|---|---|
| [adjacent\<N\>, pairwise](adjacent.md) | `ranges.h` | every `N` consecutive elements as a tuple: `(a, b), (b, c), ...` |
| [adjacent_transform\<N\>, pairwise_transform](adjacent_transform.md) | `ranges.h` | a function of every `N` consecutive elements: the differences of neighbours |
| [as_const](as_const.md) | `ranges.h` | the elements read only |
| [as_rvalue](as_rvalue.md) | `ranges.h` | the elements as rvalues: what reads them moves them out |
| [cartesian_product](cartesian_product.md) | `ranges.h` | every tuple of one element of each range, the last turning fastest |
| [chunk](chunk.md) | `ranges.h` | consecutive pieces of `n` elements, the last one shorter |
| [chunk_by](chunk_by.md) | `ranges.h` | runs of elements, a run ending where a predicate of two neighbours is false |
| [enumerate](enumerate.md) | `ranges.h` | each element with its index |
| [join_with](join_with.md) | `ranges.h` | the inner ranges of a range one after another, a pattern between each two |
| [repeat](repeat.md) | `ranges.h` | one value given `n` times, or without end |
| [slide](slide.md) | `ranges.h` | every window of `n` consecutive elements |
| [stride](stride.md) | `ranges.h` | every `n`-th element, from the first |
| [zip](zip.md) | `ranges.h` | the elements of several ranges side by side, as long as the shortest |
| [zip_transform](zip_transform.md) | `ranges.h` | a function of the elements of several ranges side by side |

## Views of the standard

The views of C++20's `std::views`, under `sgcl::views` as they are: `all`, `common`, `counted`, `drop`,
`drop_while`, `elements`, `empty`, `filter`, `iota`, `istream`, `join`, `keys`, `lazy_split`, `reverse`, `single`,
`split`, `take`, `take_while`, `transform`, `values`. Their pages are the standard's.

## See also

- [sgcl::ranges](../ranges/README.md): `ranges::to` and the algorithms of C++23
- [range](../range/README.md): `range(n)`, the counted loop of the library, beside `views::iota`
- [sgcl::core](../README.md)
