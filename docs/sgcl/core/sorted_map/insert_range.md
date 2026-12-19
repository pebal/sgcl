[sgcl](../../README.md) › [core](../README.md) › [sorted_map](README.md)

# sgcl::sorted_map\<Key, T, Compare\>::insert_range

```cpp
template<std::ranges::input_range R>
void insert_range(R&& r);
```

Inserts the elements of the range `r` (C++23): pairs, or tuples of two (`views::zip(keys, values)`,
`views::enumerate(v)`), each made a `value_type` of its two elements; an element whose key is there already, or came
earlier in `r`, is not inserted, as [insert](insert.md) keeps the first. The end of `r` may be a sentinel of another
type than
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
    sorted_map<string, int> ages = {{"ann", 31}};
    vector<string> names = {"bob", "ann", "eve"};
    vector<int> years = {27, 99, 45};
    ages.insert_range(views::zip(names, years));
    println("{} {}", ages.size(), ages.count("ann"));
}
```

Output:

```text
3 1
```

## See also

- [insert](insert.md): one element, two iterators, a list, a node
- [sgcl::sorted_map\<Key, T, Compare\>](README.md)
