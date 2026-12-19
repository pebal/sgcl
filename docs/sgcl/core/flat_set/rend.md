[sgcl](../../README.md) › [core](../README.md) › [flat_set](README.md)

# sgcl::flat_set\<Key, Compare\>::rend, crend

```cpp
const_reverse_iterator rend() const noexcept;     // (1)
const_reverse_iterator crend() const noexcept;    // (2)
```

Returns an iterator to the place before the first element, the end of the reverse order. It is not dereferenced. The iterator is a raw pointer into the vector of the keys, to a
`const` key: a key is not changed in place.

## Parameters

None.

## Return value

A reverse iterator to the place before the first element.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <iterator>

using namespace sgcl;

int main() {
    flat_set<int> s = {2, 1, 3};
    println("{} {}", s.rend() - s.rbegin(), *std::prev(s.rend()));
}
```

Output:

```text
3 1
```

## See also

- [rbegin, crbegin](rbegin.md): a reverse iterator to the beginning
- [sgcl::flat_set\<Key, Compare\>](README.md)
