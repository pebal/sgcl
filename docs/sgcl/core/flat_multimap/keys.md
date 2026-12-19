[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::keys

```cpp
const key_container_type& keys() const noexcept;
```

Returns the vector of the keys, sorted: a [vector](../vector/README.md) and so a contiguous range with its
own members, in place of the view over the pairs that [mixin::lookup](../mixin/lookup/README.md) gives other maps.

## Parameters

None.

## Return value

A reference to the vector of the keys, valid while the map is.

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

- [values](values.md): the vector of the values
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
