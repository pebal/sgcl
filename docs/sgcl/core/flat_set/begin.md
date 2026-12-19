[sgcl](../../README.md) › [core](../README.md) › [flat_set](README.md)

# sgcl::flat_set\<Key, Compare\>::begin, cbegin

```cpp
const_iterator begin() const noexcept;     // (1)
const_iterator cbegin() const noexcept;    // (2)
```

Returns an iterator to the first element. The iterator is a raw pointer into the vector of the keys, to a
`const` key: a key is not changed in place.

## Parameters

None.

## Return value

An iterator to the first element.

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
    flat_set<int> s = {2, 1, 3};
    println("{} {}", *s.begin(), s.begin()[1]);
}
```

Output:

```text
1 2
```

## See also

- [end, cend](end.md): an iterator to the end
- [sgcl::flat_set\<Key, Compare\>](README.md)
