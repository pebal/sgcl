[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::lower_bound

```cpp
const_iterator lower_bound(const key_type& key) const noexcept;                                // (1)
template<class K> const_iterator lower_bound(const K& key) const noexcept(/* see below */);    // (2)
```

Finds the first element whose key is not less than `key`: the position where `key` is not before every key before it. A
binary search without a branch on the comparison.

- (2) Take part only when `Compare` declares `is_transparent`.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key to compare the elements with |

## Return value

An iterator to that element, or [end()](end.md) when there is none.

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
    flat_multiset<int> s = {10, 20, 30};
    println("{} {}", *s.lower_bound(15), *s.lower_bound(20));
    println("{}", s.lower_bound(40) == s.end());
}
```

Output:

```text
20 20
true
```

## See also

- [upper_bound](upper_bound.md): the first element whose key is greater than a key
- [equal_range](equal_range.md): the range of the elements under a key
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
