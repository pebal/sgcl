[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::equal_range

```cpp
pair<iterator, iterator> equal_range(const key_type& key) noexcept;                                // (1)
pair<const_iterator, const_iterator> equal_range(const key_type& key) const noexcept;              // (2)
template<class K>
pair<iterator, iterator> equal_range(const K& key) noexcept(/* see below */);                      // (3)
template<class K>
pair<const_iterator, const_iterator> equal_range(const K& key) const noexcept(/* see below */);    // (4)
```

The range of the elements under `key`: [lower_bound](lower_bound.md) and [upper_bound](upper_bound.md) of `key` together.

- (3–4) Take part only when `Compare` declares `is_transparent`.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key of the elements |

## Return value

A pair of iterators, the first element under `key` and the one after the last; both the position where
`key` would go when it is absent.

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
    flat_multimap<int, string> m = {{1, "a"}, {2, "b"}, {2, "c"}, {3, "d"}};
    auto [first, last] = m.equal_range(2);
    for (auto it = first; it != last; ++it) {
        println("{} {}", it->first, it->second);
    }
}
```

Output:

```text
2 b
2 c
```

## See also

- [count](count.md): the number of elements under a key
- [find](find.md): finds the element under a key
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
