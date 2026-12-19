[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::find

```cpp
iterator find(const key_type& key) noexcept;                                            // (1)
const_iterator find(const key_type& key) const noexcept;                                // (2)
template<class K> iterator find(const K& key) noexcept(/* see below */);                // (3)
template<class K> const_iterator find(const K& key) const noexcept(/* see below */);    // (4)
```

Finds the first of the elements under `key`: a binary search over the sorted keys, ceil(log2 n) comparisons, no allocation and no write
barrier.

- (3–4) Take part only when `Compare` declares `is_transparent`, as `std::less` of a [string](../string/README.md)
  does: a literal or a `std::string_view` looks up a `string` key without building one.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key of the element to find |

## Return value

An iterator to the first of the elements under `key`, or [end()](end.md) when there is none.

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
    flat_multimap<string, int> m = {{"apple", 1}, {"pear", 2}, {"pear", 3}};
    auto it = m.find("pear");  // no string is built for the literal
    println("{} {}", it->second, m.find("plum") == m.end());
}
```

Output:

```text
2 true
```

## See also

- [contains](contains.md): checks whether the map holds a key
- [lower_bound](lower_bound.md): the first element whose key is not less than a key
- [equal_range](equal_range.md): the range of the elements under a key
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
