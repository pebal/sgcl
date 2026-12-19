[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::count

```cpp
size_type count(const key_type& key) const noexcept;                                // (1)
template<class K> size_type count(const K& key) const noexcept(/* see below */);    // (2)
```

Counts the elements under `key`.

- (2) Takes part only when `Compare` declares `is_transparent`: a key of another type is compared as it is.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key to look for |

## Return value

The number of elements under `key`.

## Complexity

Logarithmic in the size of the map, two searches for the ends of the equal keys.

## Exceptions

- (1) None.
- (2) What the calls of `Compare` with a `K` throw; none when they are noexcept or `Compare` is a function object of `std`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<string, int> m = {{"a", 1}, {"b", 2}, {"a", 3}};
    println("{} {} {}", m.count("a"), m.count("b"), m.count("z"));
}
```

Output:

```text
2 1 0
```

## See also

- [find](find.md): finds the element under a key
- [equal_range](equal_range.md): the range of the elements under a key
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
