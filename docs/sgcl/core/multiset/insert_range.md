[sgcl](../../README.md) › [core](../README.md) › [multiset](README.md)

# sgcl::multiset\<Key, Hash, KeyEqual\>::insert_range

```cpp
template<std::ranges::input_range R>
void insert_range(R&& r);
```

Inserts the elements of the range `r` (C++23): elements a `value_type` is made of; every element is inserted, beside
those of an equivalent key. The end of `r` may be a sentinel of another type than
its iterator.

Each element is inserted as [insert](insert.md) inserts one: its key hashed and looked up where it is, and copied
into its node once, when it is new.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range of the elements |

## Return value

None.

## Complexity

Linear in the size of `r` on average.

## Exceptions

What the construction of an element from one of `r` throws, and the iteration of `r`. The elements inserted before a
throw stay.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    multiset<int> s = {5};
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
- [sgcl::multiset\<Key, Hash, KeyEqual\>](README.md)
