[sgcl](../../README.md) › [immutable](../README.md) › [map](README.md)

# sgcl::immutable::map\<Key, T, Hash, KeyEqual\>::merge_with

```cpp
template<class F>
map merge_with(const map& other, F f) const;
```

Returns the union of this map and `other` with `f(mine, theirs)` as the value of every key both have (Clojure's
`merge-with`); a key one of them has alone keeps its value. Both maps are unchanged. The two tries are walked together, slot by slot: a subtrie the two share (one node address) is taken whole without a
look inside, a slot one of them has alone is linked as it is, and the elements are read only where both have a slot
that is not one shared subtrie. A subtrie the two
share holds keys both have: `f` is called for each of its elements, with the element's value twice.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the map whose elements are added |
| `f` | a function of the two values of a key both have, `T(const T& mine, const T& theirs)` |

## Return value

The union, its values under the keys both have given by `f`.

## Complexity

Linear in the parts of the two tries that differ, not in their sizes: a subtrie the two share costs one comparison. A subtrie the two share is walked once for `f`.

## Exceptions

What `f` throws, and the copy of `value_type`. No map is made then.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::map<string, int> a = {{"x", 1}, {"y", 2}};
    immutable::map<string, int> b = {{"y", 10}, {"z", 20}};
    auto sum = a.merge_with(b, [](int mine, int theirs) { return mine + theirs; });
    println("{} {} {}", sum.at("x"), sum.at("y"), sum.at("z"));
}
```

Output:

```text
1 12 20
```

## See also

- [merge](merge.md): the union, this map's values kept
- [sgcl::immutable::map\<Key, T, Hash, KeyEqual\>](README.md)
