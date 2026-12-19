[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::values_of

```cpp
template<class K> auto values_of(const K& key) noexcept(/* see below */);          // (1)
template<class K> auto values_of(const K& key) const noexcept(/* see below */);    // (2)
```

Returns the values under `key` as a run of the vector of the values, in place of the view of
[mixin::lookup](../mixin/lookup/README.md): the values of equal keys lie next to each other. `K` is `key_type`, or
another type when `Compare` declares `is_transparent`.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key of the values |

## Return value

A `std::ranges::subrange` of the vector of the values: (1) of its iterators, (2) of its const iterators; empty when
the key is absent.

## Complexity

Logarithmic in the size of the map.

## Exceptions

What the calls of `Compare` with a `K` throw; none with a `key_type`, or when they are noexcept.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<string, int> m = {{"a", 1}, {"b", 2}, {"b", 3}};
    for (int v : m.values_of("b")) {
        println("{}", v);
    }
}
```

Output:

```text
2
3
```

## See also

- [equal_range](equal_range.md): the range of the elements under a key
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
