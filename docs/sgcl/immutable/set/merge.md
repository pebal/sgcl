[sgcl](../../README.md) › [immutable](../README.md) › [set](README.md)

# sgcl::immutable::set\<Key, Hash, KeyEqual\>::merge

```cpp
set merge(const set& other) const noexcept(std::is_nothrow_copy_constructible_v<Key>);
```

Returns the union of this set and `other`: every key of either. Both sets are unchanged. The two tries are walked together, slot by slot: a subtrie the two share (one node address) is taken whole without a
look inside, a slot one of them has alone is linked as it is, and the elements are read only where both have a slot
that is not one shared subtrie. The result is this set itself when `other` adds nothing.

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
    auto u = a.merge(b);
    println("{} {} {}", u.size(), u.contains(4), a.merge(immutable::set<int>()) == a);
}
```

Output:

```text
4 true true
```

## See also

- [intersect](intersect.md), [subtract](subtract.md): the other two of the algebra
- [insert](insert.md): the set with one key added
- [sgcl::immutable::set\<Key, Hash, KeyEqual\>](README.md)
