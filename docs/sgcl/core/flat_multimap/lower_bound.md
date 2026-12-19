[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::lower_bound

```cpp
iterator lower_bound(const key_type& key) noexcept;                                            // (1)
const_iterator lower_bound(const key_type& key) const noexcept;                                // (2)
template<class K> iterator lower_bound(const K& key) noexcept(/* see below */);                // (3)
template<class K> const_iterator lower_bound(const K& key) const noexcept(/* see below */);    // (4)
```

Finds the first element whose key is not less than `key`: the position where `key` is not before every key before it. A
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
    println("{} {}", m.lower_bound(15)->second, m.lower_bound(20)->second);
    println("{}", m.lower_bound(40) == m.end());
}
```

Output:

```text
twenty twenty
true
```

## See also

- [upper_bound](upper_bound.md): the first element whose key is greater than a key
- [equal_range](equal_range.md): the range of the elements under a key
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
