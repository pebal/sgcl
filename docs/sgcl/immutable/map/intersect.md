[sgcl](../../README.md) › [immutable](../README.md) › [map](README.md)

# sgcl::immutable::map\<Key, T, Hash, KeyEqual\>::intersect

```cpp
map intersect(const map& other) const noexcept(std::is_nothrow_copy_constructible_v<value_type>);
```

Returns the elements of this map whose keys `other` has, with this map's values. Both maps are unchanged. The two tries are walked together, slot by slot: a subtrie the two share (one node address) is taken whole without a
look inside, a slot one of them has alone is linked as it is, and the elements are read only where both have a slot
that is not one shared subtrie. A
node left with one element is folded into its parent, as `erase` leaves it; the result is this map itself when
`other` has every key of it.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the map whose keys are kept |

## Return value

The intersection, the elements of this map.

## Complexity

Linear in the parts of the two tries that differ, not in their sizes: a subtrie the two share costs one comparison.

## Exceptions

What the copy constructor of `value_type` throws (the slots rebuilt); none when it is noexcept. No map is made then.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::map<string, int> a = {{"x", 1}, {"y", 2}};
    immutable::map<string, int> b = {{"y", 10}, {"z", 20}};
    auto both = a.intersect(b);
    println("{} {} {}", both.size(), both.at("y"), both.contains("x"));
}
```

Output:

```text
1 2 false
```

## See also

- [subtract](subtract.md): the elements whose keys the other map has not
- [merge](merge.md): the union
- [sgcl::immutable::map\<Key, T, Hash, KeyEqual\>](README.md)
