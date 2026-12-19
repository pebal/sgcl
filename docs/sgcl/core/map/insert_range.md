[sgcl](../../README.md) › [core](../README.md) › [map](README.md)

# sgcl::map\<Key, T, Hash, KeyEqual\>::insert_range

```cpp
template<std::ranges::input_range R>
void insert_range(R&& r);
```

Inserts the elements of the range `r` (C++23): pairs, or tuples of two (`views::zip(keys, values)`,
`views::enumerate(v)`), each made a `value_type` of its two elements; an element whose key is there already, or came
earlier in `r`, is not inserted, as [insert](insert.md) keeps the first. The end of `r` may be a sentinel of another
type than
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
    map<string, int> ages = {{"ann", 31}};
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
- [sgcl::map\<Key, T, Hash, KeyEqual\>](README.md)
