[sgcl](../../README.md) › [core](../README.md) › [deque](README.md)

# sgcl::deque\<T\>::insert_range

```cpp
template<std::ranges::input_range R>
iterator insert_range(const_iterator pos, R&& r);
```

Inserts the elements of the range `r` before `pos`, each made from what the range gives (C++23). The elements of
`r` convert to `T`; `r` is not this deque. The end of `r` may be a sentinel of another type than its iterator.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the element before which the new ones go; `end()` appends |
| `r` | the range of the elements |

## Return value

An iterator to the first inserted element, or `pos` when `r` is empty.

## Complexity

Linear in the size of `r`, plus linear in the distance to the nearer end.

## Exceptions

- `length_error` when the size would pass `max_size()`.
- What the construction of `T` from an element of `r` throws, and the iteration of `r`.

The elements made before a throw are destroyed again: the container is as it was before the call when it
reallocates, and consistent, every element destroyed once, otherwise.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    deque<int> c = {1, 5};
    auto it = c.insert_range(std::next(c.begin()), views::iota(2, 5));
    println("{}, it -> {}", c, *it);
}
```

Output:

```text
[1, 2, 3, 4, 5], it -> 2
```

## See also

- [append_range](append_range.md), [prepend_range](prepend_range.md): at an end
- [insert](insert.md): the elements of two iterators, a value, copies
- [sgcl::deque\<T\>](README.md)
