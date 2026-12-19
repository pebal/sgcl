[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::contains

```cpp
bool contains(const key_type& key) const noexcept;                                // (1)
template<class K> bool contains(const K& key) const noexcept(/* see below */);    // (2)
```

Checks whether the map holds an element under `key`.

- (2) Takes part only when `Compare` declares `is_transparent`: a key of another type is compared as it is.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key to look for |

## Return value

`true` when an element under `key` is there, else `false`.

## Complexity

Logarithmic in the size of the map.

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
    println("{} {} {}", m.contains("a"), m.contains("b"), m.contains("z"));
}
```

Output:

```text
true true false
```

## See also

- [find](find.md): finds the element under a key
- [equal_range](equal_range.md): the range of the elements under a key
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
