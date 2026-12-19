[sgcl](../../README.md) › [core](../README.md) › ranges

# sgcl::ranges

```cpp
#include <sgcl/core/ranges.h>   // namespace sgcl::ranges; not in <sgcl/core.h>
```

The algorithms of the standard library's ranges and the ones C++23 adds, under one name, for a library that is
C++20. `sgcl::ranges` holds every name of `std::ranges` (`sort`, `find`, `subrange`, `begin`, the concepts, ...) and
declares the C++23 ones beside them: `to`, `contains`, `contains_subrange`, `starts_with`, `ends_with`,
`find_last`, `find_last_if`, `find_last_if_not`, the six folds and `iota`. Under `using namespace sgcl;` a program
writes `ranges::sort` and `ranges::to` alike; `ranges::views` is [sgcl::views](../views/README.md).

Each C++23 name is the standard library's own when the standard library of the build has it, as its feature-test
macro says, and the library's own, written from the C++23 wording, when it does not: the same results under
`-std=c++20` and `-std=c++23`. A family stays one: the folds are the library's own until the standard library
announces all six.

## The rules

- `ranges::to` accepts what the C++23 standard's accepts, nothing more, so that a program does not change when the
  standard's takes its place; it builds every container of the library by its range constructor.
- `to<std::vector<tracked_ptr<T>>>()` compiles and breaks the rule of the handles: a `tracked_ptr` in `new` memory
  is never traced. The library's `to<vector<tracked_ptr<T>>>()` is the form (a debug build stops at the first
  element otherwise, and `tools/lint_handles.py` finds it on a page).
- The algorithms that need a forward range (`contains_subrange`, `find_last`, `fold_right`) refuse a single-pass
  one at compile time; `ends_with` needs each side forward or sized.

## Functions

| Function | Header | Description |
|---|---|---|
| [contains](contains.md) | `ranges.h` | whether a range holds a value |
| [contains_subrange](contains_subrange.md) | `ranges.h` | whether a range holds another as consecutive elements |
| [ends_with](ends_with.md) | `ranges.h` | whether a range ends with another |
| [find_last, find_last_if, find_last_if_not](find_last.md) | `ranges.h` | the last element that matches, as a `subrange` to the end |
| [fold_left](fold_left.md) | `ranges.h` | a value made of the elements from the left: `f(f(f(init, a), b), c)` |
| [fold_left_first](fold_left_first.md) | `ranges.h` | the same, the first element the initial value; `nullopt` for an empty range |
| [fold_left_first_with_iter](fold_left_first_with_iter.md) | `ranges.h` | `fold_left_first` and the end it reached |
| [fold_left_with_iter](fold_left_with_iter.md) | `ranges.h` | `fold_left` and the end it reached |
| [fold_right](fold_right.md) | `ranges.h` | a value made of the elements from the right: `f(a, f(b, f(c, init)))` |
| [fold_right_last](fold_right_last.md) | `ranges.h` | the same, the last element the initial value; `nullopt` for an empty range |
| [iota](iota.md) | `ranges.h` | writes ascending values into a range |
| [starts_with](starts_with.md) | `ranges.h` | whether a range begins with another |
| [to](to.md) | `ranges.h` | a container made of a range: `r | ranges::to<vector>()` |

## Classes

| Class | Header | Description |
|---|---|---|
| `in_value_result<I, T>` | `ranges.h` | what the `_with_iter` folds return: `in`, where the walk stopped, and `value` |
| `fold_left_with_iter_result<I, T>`, `fold_left_first_with_iter_result<I, T>` | `ranges.h` | `in_value_result` under the names of the two folds |
| `out_value_result<O, T>`, `iota_result<O, T>` | `ranges.h` | what `iota` returns: `out`, the end it wrote to, and `value`, the next value |

## Constants

| Constant | Header | Description |
|---|---|---|
| `from_range` | `core.h` | of type `from_range_t` (in `sgcl::`): tells a container's constructor that its argument is a range to take the elements of, as C++23's `std::from_range`; the standard's own when the build has it |

## See also

- [sgcl::views](../views/README.md): the views of C++23
- [the mixins](../mixin/README.md): the algorithms a container of the library has as its members
- [sgcl::core](../README.md)
