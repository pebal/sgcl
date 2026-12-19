[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::find

```cpp
const_iterator find(const key_type& key) const noexcept;                                // (1)
template<class K> const_iterator find(const K& key) const noexcept(/* see below */);    // (2)
```

Finds the first of the elements under `key`: a binary search over the sorted keys, ceil(log2 n) comparisons, no allocation and no write
barrier.

- (2) Takes part only when `Compare` declares `is_transparent`, as `std::less` of a [string](../string/README.md)
  does: a literal or a `std::string_view` looks up a `string` key without building one.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key of the element to find |

## Return value

An iterator to the first of the elements under `key`, or [end()](end.md) when there is none.

## Complexity

Logarithmic in the size of the set.

## Exceptions

- (1) None.
- (2) What the calls of `Compare` with a `K` throw; none when they are noexcept or `Compare` is a function object of `std`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multiset<string> s = {"apple", "pear", "pear"};
    auto it = s.find("pear");  // no string is built for the literal
    println("{} {}", it - s.begin(), s.find("plum") == s.end());
}
```

Output:

```text
1 true
```

## See also

- [contains](contains.md): checks whether the set holds a key
- [lower_bound](lower_bound.md): the first element whose key is not less than a key
- [equal_range](equal_range.md): the range of the elements under a key
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
