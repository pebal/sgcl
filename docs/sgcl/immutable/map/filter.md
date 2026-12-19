[sgcl](../../README.md) › [immutable](../README.md) › [map](README.md)

# sgcl::immutable::map\<Key, T, Hash, KeyEqual\>::filter

```cpp
template<class Pred>
map filter(Pred pred) const noexcept(/* see below */);
```

Returns the elements `pred` accepts; this map is unchanged. `pred` is called once with each element (a pair of the key
and the value), in the order of the trie. The nodes on the paths to the elements left out are copied, a node left with
one element folded into its parent as `erase` leaves it, and every other node shared: the result is this map itself
when `pred` accepts every element.

## Parameters

| Parameter | Description |
|---|---|
| `pred` | a predicate of an element, `bool(const value_type&)` |

## Return value

The map of the elements `pred` accepts.

## Complexity

Linear in `size()`: one call of `pred` per element; the nodes copied are those holding an element left out.

## Exceptions

What `pred` throws, and the copy of `value_type`; none when both are noexcept. No map is made then.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::map<string, int> m = {{"a", 1}, {"b", 2}, {"c", 3}};
    auto odd = m.filter([](const auto& e) { return e.second % 2 == 1; });
    println("{} {}", odd.size(), odd.contains("b"));
    println("{}", m.filter([](const auto&) { return true; }) == m);
}
```

Output:

```text
2 false
true
```

## See also

- [update_if](update_if.md): new values for the elements a predicate accepts
- [erase](erase.md): the map without one key
- [sgcl::immutable::map\<Key, T, Hash, KeyEqual\>](README.md)
