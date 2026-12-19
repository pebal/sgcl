[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::end, cend

```cpp
const_iterator end() const noexcept;     // (1)
const_iterator cend() const noexcept;    // (2)
```

Returns an iterator to the place after the last element. It is not dereferenced. The iterator is a raw pointer into the vector of the keys, to a
`const` key: a key is not changed in place.

## Parameters

None.

## Return value

An iterator to the place after the last element.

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
    flat_multiset<int> s = {2, 1, 1, 3};
    println("{} {}", s.end() - s.begin(), *(s.end() - 1));
}
```

Output:

```text
4 3
```

## See also

- [begin, cbegin](begin.md): an iterator to the beginning
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
