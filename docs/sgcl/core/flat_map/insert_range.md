[sgcl](../../README.md) › [core](../README.md) › [flat_map](README.md)

# sgcl::flat_map\<Key, T, Compare\>::insert_range

```cpp
template<std::ranges::input_range R>
void insert_range(R&& r);
```

Inserts the elements of the range `r` (C++23): pairs, or tuples of two (`views::zip(keys, values)`,
`views::enumerate(v)`), each made a `value_type` of its two elements; an element whose key is there already, or came
earlier in `r`, is not inserted, as [insert](insert.md) keeps the first. The end of `r` may be a sentinel of another
type than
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
    flat_map<string, int> ages = {{"ann", 31}};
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
- [sgcl::flat_map\<Key, T, Compare\>](README.md)
