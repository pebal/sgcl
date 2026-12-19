[sgcl](../../README.md) › [immutable](../README.md) › [set](README.md)

# sgcl::immutable::set\<Key, Hash, KeyEqual\>::subtract

```cpp
set subtract(const set& other) const noexcept(std::is_nothrow_copy_constructible_v<Key>);
```

Returns the keys of this set that `other` has not. Both sets are unchanged. The two tries are walked together, slot by slot: a subtrie the two share (one node address) is taken whole without a
look inside, a slot one of them has alone is linked as it is, and the elements are read only where both have a slot
that is not one shared subtrie. A subtrie the two share is dropped whole; the result is this set itself when `other` has none of its keys.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the other set |

## Return value

The new set.

## Complexity

Linear in the parts of the two tries that differ, not in their sizes: a subtrie the two share costs one comparison.

## Exceptions

What the copy constructor of `Key` throws (the slots rebuilt); none when it is noexcept. No set is made then.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::set<int> a = {1, 2, 3};
    immutable::set<int> b = {2, 3, 4};
    auto only_a = a.subtract(b);
    println("{} {}", only_a.size(), only_a.contains(1));
}
```

Output:

```text
1 true
```

## See also

- [intersect](intersect.md): the keys the other set has
- [erase](erase.md): the set without one key
- [sgcl::immutable::set\<Key, Hash, KeyEqual\>](README.md)
