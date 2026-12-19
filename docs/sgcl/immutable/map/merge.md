[sgcl](../../README.md) › [immutable](../README.md) › [map](README.md)

# sgcl::immutable::map\<Key, T, Hash, KeyEqual\>::merge

```cpp
map merge(const map& other) const noexcept(std::is_nothrow_copy_constructible_v<value_type>);
```

Returns the union of this map and `other`: every element of this map, and every element of `other` whose key this map
has not; where both have a key, this map's value stays, as `std::map::merge` keeps the element already there. Both
maps are unchanged. The two tries are walked together, slot by slot: a subtrie the two share (one node address) is taken whole without a
look inside, a slot one of them has alone is linked as it is, and the elements are read only where both have a slot
that is not one shared subtrie. The result shares every untouched subtree of both, and is this map
itself when `other` adds nothing (`other` itself when this map is empty).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the map whose elements are added under the keys this map has not |

## Return value

The union, of `size()` plus the number of keys of `other` this map has not.

## Complexity

Linear in the parts of the two tries that differ, not in their sizes: a subtrie the two share costs one comparison. The size of the result counts the keys `other` adds from the slots it has alone, walked once.

## Exceptions

What the copy constructor of `value_type` throws (the slots both maps fill, rebuilt); none when it is noexcept. No map is made then.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::map<string, int> defaults = {{"port", 80}, {"workers", 4}};
    immutable::map<string, int> file = {{"port", 8080}};
    auto config = file.merge(defaults);  // the file's values win
    println("{} {} {}", config.size(), config.at("port"), config.at("workers"));
    println("{}", defaults.merge(immutable::map<string, int>()) == defaults);
}
```

Output:

```text
2 8080 4
true
```

## See also

- [merge_with](merge_with.md): the union with a function of the two values
- [intersect](intersect.md), [subtract](subtract.md): the other two of the algebra
- [set](set.md): one value under one key
- [sgcl::immutable::map\<Key, T, Hash, KeyEqual\>](README.md)
