[sgcl](../../README.md) › [core](../README.md) › [vector](README.md)

# sgcl::vector\<T\>::insert_range

```cpp
template<std::ranges::input_range R>
iterator insert_range(const_iterator pos, R&& r);
```

Inserts the elements of the range `r` before `pos`, each made from what the range gives (C++23). The elements of
`r` convert to `T`; `r` is neither this vector nor a view of its buffer (a `slice` or a `span` of it, which after a
`clear()` still views the room past `size()` that the new elements take). The end of `r` may be a sentinel of another type than its iterator.

A sized or forward range is counted first and the room made once, a growth past the capacity in a fresh buffer; a
single-pass range is collected first and then inserted by moving, as [insert](insert.md) does with two iterators.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the element before which the new ones go; `end()` appends |
| `r` | the range of the elements |

## Return value

An iterator to the first inserted element, or `pos` when `r` is empty.

## Complexity

Linear in the size of `r`, plus linear in the distance between `pos` and the end.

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
    vector<int> v = {1, 5};
    auto it = v.insert_range(v.begin() + 1, views::iota(2, 5));
    println("{}, it -> {}", v, *it);
    v.insert_range(v.end(), views::iota(6) | views::take(2));  // a sentinel of another type
    println("{}", v);
}
```

Output:

```text
[1, 2, 3, 4, 5], it -> 2
[1, 2, 3, 4, 5, 6, 7]
```

## See also

- [append_range](append_range.md): at the end
- [insert](insert.md): the elements of two iterators, a value, copies
- [sgcl::vector\<T\>](README.md)
