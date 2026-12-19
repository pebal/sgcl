[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::values

```cpp
const mapped_container_type& values() const noexcept;
```

Returns the vector of the values, each at the position of its key in [keys](keys.md).

## Parameters

None.

## Return value

A reference to the vector of the values, valid while the map is.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<string, int> m = {{"b", 2}, {"a", 1}, {"b", 3}};
    println("{} {}", m.keys(), m.values());
    println("{}", m.keys().as_slice(1));
}
```

Output:

```text
["a", "b", "b"] [1, 2, 3]
["b", "b"]
```

## See also

- [keys](keys.md): the vector of the keys
- [values_of](values_of.md): the values under one key
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
