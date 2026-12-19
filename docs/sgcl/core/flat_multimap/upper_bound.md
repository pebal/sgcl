[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::upper_bound

```cpp
iterator upper_bound(const key_type& key) noexcept;                                            // (1)
const_iterator upper_bound(const key_type& key) const noexcept;                                // (2)
template<class K> iterator upper_bound(const K& key) noexcept(/* see below */);                // (3)
template<class K> const_iterator upper_bound(const K& key) const noexcept(/* see below */);    // (4)
```

Finds the first element whose key is greater than `key`: the position where `key` comes after every key before it. A
binary search without a branch on the comparison.

- (3–4) Take part only when `Compare` declares `is_transparent`.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key to compare the elements with |

## Return value

An iterator to that element, or [end()](end.md) when there is none.

## Complexity

Logarithmic in the size of the map.

## Exceptions

- (1–2) None.
- (3–4) What the calls of `Compare` with a `K` throw; none when they are noexcept or `Compare` is a function object of `std`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<int, string> m = {{10, "ten"}, {20, "twenty"}, {30, "thirty"}};
    println("{} {}", m.upper_bound(15)->second, m.upper_bound(20)->second);
    println("{}", m.upper_bound(40) == m.end());
}
```

Output:

```text
twenty thirty
true
```

## See also

- [lower_bound](lower_bound.md): the first element whose key is not less than a key
- [equal_range](equal_range.md): the range of the elements under a key
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
