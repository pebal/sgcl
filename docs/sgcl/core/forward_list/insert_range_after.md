[sgcl](../../README.md) › [core](../README.md) › [forward_list](README.md)

# sgcl::forward_list\<T\>::insert_range_after

```cpp
template<std::ranges::input_range R>
iterator insert_range_after(const_iterator pos, R&& r);
```

Inserts the elements of the range `r` after `pos`, in their order (C++23). The elements of `r` convert to `T`;
`r` is not this list. The end of `r` may be a sentinel of another type than its iterator.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the element after which the new ones go; `before_begin()` inserts at the front |
| `r` | the range of the elements |

## Return value

An iterator to the last inserted element, or `pos` when `r` is empty.

## Complexity

Linear in the size of `r`.

## Exceptions

- What the construction of `T` from an element of `r` throws, and the iteration of `r`.

The nodes are made first and linked after the last one: a throw leaves the list as it was.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    forward_list<int> c = {1, 5};
    auto it = c.insert_range_after(c.begin(), views::iota(2, 5));
    println("{}, it -> {}", c, *it);
}
```

Output:

```text
[1, 2, 3, 4, 5], it -> 4
```

## See also

- [prepend_range](prepend_range.md): at the front
- [insert_after](insert_after.md): the elements of two iterators, a value, copies
- [sgcl::forward_list\<T\>](README.md)
