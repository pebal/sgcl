[sgcl](../../README.md) › [core](../README.md) › [flat_map](README.md)

# sgcl::flat_map\<Key, T, Compare\>::operator[]

```cpp
mapped_type& operator[](const key_type& key);    // (1)
mapped_type& operator[](key_type&& key);         // (2)
```

Returns the value under `key`, inserting a value-initialized one first when the key is absent (the keys
and the values after it moving up).

- (2) The key is moved into the map when it is inserted.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key of the element |

## Return value

A reference to the value under `key`.

## Complexity

Logarithmic in the size of the map, plus linear in the number of elements after the place of an
inserted one.

## Exceptions

What the construction of the key and of the value throws; the map is left as it was then.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_map<string, int> counts;
    for (string word : {"a", "b", "a"}) {
        ++counts[word];
    }
    println("{}", counts);
}
```

Output:

```text
{"a": 2, "b": 1}
```

## See also

- [at](at.md): the value under a key, with bounds checking
- [try_emplace](try_emplace.md): constructs an element only when the key is absent
- [sgcl::flat_map\<Key, T, Compare\>](README.md)
