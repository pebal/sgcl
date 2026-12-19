[sgcl](../../README.md) › [core](../README.md) › [list](README.md)

# sgcl::list\<T\>::insert_range

```cpp
template<std::ranges::input_range R>
iterator insert_range(const_iterator pos, R&& r);
```

Inserts the elements of the range `r` before `pos`, each made from what the range gives (C++23). The elements of
`r` convert to `T`; `r` is not this list. The end of `r` may be a sentinel of another type than its iterator.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the element before which the new ones go; `end()` appends |
| `r` | the range of the elements |

## Return value

An iterator to the first inserted element, or `pos` when `r` is empty.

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
    list<int> c = {1, 5};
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
- [sgcl::list\<T\>](README.md)
