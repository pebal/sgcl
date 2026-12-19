[sgcl](../../README.md) › [core](../README.md) › [flat_set](README.md)

# sgcl::flat_set\<Key, Compare\>::equal_range

```cpp
pair<const_iterator, const_iterator> equal_range(const key_type& key) const noexcept;              // (1)
template<class K>
pair<const_iterator, const_iterator> equal_range(const K& key) const noexcept(/* see below */);    // (2)
```

The range of the elements under `key`: [lower_bound](lower_bound.md) and [upper_bound](upper_bound.md) of `key` together, an empty range or one element.

- (2) Take part only when `Compare` declares `is_transparent`.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key of the elements |

## Return value

A pair of iterators, the first element under `key` and the one after the last; both the position where
`key` would go when it is absent.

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
    flat_set<int> s = {1, 2, 3};
    auto [first, last] = s.equal_range(2);
    println("{} {}", first - s.begin(), last - first);
}
```

Output:

```text
1 1
```

## See also

- [count](count.md): the number of elements under a key
- [find](find.md): finds the element under a key
- [sgcl::flat_set\<Key, Compare\>](README.md)
