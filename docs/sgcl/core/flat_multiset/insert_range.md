[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::insert_range

```cpp
template<std::ranges::input_range R>
void insert_range(R&& r);
```

Inserts the elements of the range `r` (C++23): elements a `value_type` is made of; every element is inserted, beside
those of an equivalent key. The end of `r` may be a sentinel of another type than
its iterator.

The elements are appended to the vectors, the appended part sorted and merged with the rest once, as
[insert](insert.md) of two iterators does.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range of the elements |

## Return value

None.

## Complexity

Linear in the size of the container, plus `N log N` for the `N` elements of `r`.

## Exceptions

What the construction and the move of an element throw, and the iteration of `r`; after a throw while the elements
are appended, the container is as it was.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multiset<int> s = {5};
    s.insert_range(vector<int>{3, 5, 1});
    s.insert_range(views::iota(7, 9));
    println("{} {}", s.size(), s.count(5));
}
```

Output:

```text
6 2
```

## See also

- [insert](insert.md): one element, two iterators, a list, a node
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
