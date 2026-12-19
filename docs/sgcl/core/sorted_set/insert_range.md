[sgcl](../../README.md) › [core](../README.md) › [sorted_set](README.md)

# sgcl::sorted_set\<Key, Compare\>::insert_range

```cpp
template<std::ranges::input_range R>
void insert_range(R&& r);
```

Inserts the elements of the range `r` (C++23): elements a `value_type` is made of; an element whose key is there
already, or came earlier in `r`, is not inserted, as [insert](insert.md) keeps the first. The end of `r` may be a
sentinel of another type than
its iterator.

Each element is inserted with the end as the hint, as [insert](insert.md) of two iterators does: a range in order
costs a constant time per element.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range of the elements |

## Return value

None.

## Complexity

Logarithmic in the size per element; amortized constant per element for a range in order.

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
    sorted_set<int> s = {5};
    s.insert_range(vector<int>{3, 5, 1});
    s.insert_range(views::iota(7, 9));
    println("{} {}", s.size(), s.count(5));
}
```

Output:

```text
5 1
```

## See also

- [insert](insert.md): one element, two iterators, a list, a node
- [sgcl::sorted_set\<Key, Compare\>](README.md)
