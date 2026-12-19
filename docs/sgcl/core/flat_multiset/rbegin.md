[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::rbegin, crbegin

```cpp
const_reverse_iterator rbegin() const noexcept;     // (1)
const_reverse_iterator crbegin() const noexcept;    // (2)
```

Returns an iterator to the last element, the first of the reverse order. The iterator is a raw pointer into the vector of the keys, to a
`const` key: a key is not changed in place.

## Parameters

None.

## Return value

A reverse iterator to the last element.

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
    for (auto it = s.rbegin(); it != s.rend(); ++it) {
        println("{}", *it);
    }
}
```

Output:

```text
3
2
1
1
```

## See also

- [rend, crend](rend.md): a reverse iterator to the end
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
