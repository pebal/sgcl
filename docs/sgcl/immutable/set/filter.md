[sgcl](../../README.md) › [immutable](../README.md) › [set](README.md)

# sgcl::immutable::set\<Key, Hash, KeyEqual\>::filter

```cpp
template<class Pred>
set filter(Pred pred) const noexcept(/* see below */);
```

Returns the keys `pred` accepts; this set is unchanged. `pred` is called once with each key, in the order of the trie.
The nodes on the paths to the keys left out are copied, a node left with one key folded into its parent, every other
node shared: the result is this set itself when `pred` accepts every key.

## Parameters

| Parameter | Description |
|---|---|
| `pred` | a predicate of a key, `bool(const Key&)` |

## Return value

The set of the keys `pred` accepts.

## Complexity

Linear in `size()`: one call of `pred` per key.

## Exceptions

What `pred` and the copy of `Key` throw; none when both are noexcept. No set is made then.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::set<int> s = {1, 2, 3, 4, 5, 6};
    auto even = s.filter([](int k) { return k % 2 == 0; });
    println("{} {} {}", even.size(), even.contains(4), even.contains(5));
}
```

Output:

```text
3 true false
```

## See also

- [subtract](subtract.md): the keys another set has not
- [sgcl::immutable::set\<Key, Hash, KeyEqual\>](README.md)
