[sgcl](../../README.md) › [immutable](../README.md) › [set](README.md)

# sgcl::immutable::set\<Key, Hash, KeyEqual\>::intersect

```cpp
set intersect(const set& other) const noexcept(std::is_nothrow_copy_constructible_v<Key>);
```

Returns the keys of this set that `other` has. Both sets are unchanged. The two tries are walked together, slot by slot: a subtrie the two share (one node address) is taken whole without a
look inside, a slot one of them has alone is linked as it is, and the elements are read only where both have a slot
that is not one shared subtrie. A node left with one key is folded into its parent, as `erase` leaves it; the result is this set itself when
`other` has all its keys.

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
    auto both = a.intersect(b);
    println("{} {} {}", both.size(), both.contains(2), both.contains(1));
}
```

Output:

```text
2 true false
```

## See also

- [subtract](subtract.md): the keys the other set has not
- [merge](merge.md): the union
- [sgcl::immutable::set\<Key, Hash, KeyEqual\>](README.md)
