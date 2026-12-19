[sgcl](../../README.md) › [immutable](../README.md) › [map](README.md)

# sgcl::immutable::map\<Key, T, Hash, KeyEqual\>::subtract

```cpp
map subtract(const map& other) const noexcept(std::is_nothrow_copy_constructible_v<value_type>);
```

Returns the elements of this map whose keys `other` has not. Both maps are unchanged. The two tries are walked together, slot by slot: a subtrie the two share (one node address) is taken whole without a
look inside, a slot one of them has alone is linked as it is, and the elements are read only where both have a slot
that is not one shared subtrie. A subtrie the two share
is dropped whole; the result is this map itself when `other` has none of its keys.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the map whose keys are left out |

## Return value

The difference, the elements of this map.

## Complexity

Linear in the parts of the two tries that differ, not in their sizes: a subtrie the two share costs one comparison. A subtrie the two share is counted (walked once) for the size of the result.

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
    auto only_a = a.subtract(b);
    println("{} {}", only_a.size(), only_a.at("x"));
}
```

Output:

```text
1 1
```

## See also

- [intersect](intersect.md): the elements whose keys the other map has
- [erase](erase.md): the map without one key
- [sgcl::immutable::map\<Key, T, Hash, KeyEqual\>](README.md)
