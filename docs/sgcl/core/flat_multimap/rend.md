[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::rend, crend

```cpp
reverse_iterator rend() noexcept;                 // (1)
const_reverse_iterator rend() const noexcept;     // (2)
const_reverse_iterator crend() const noexcept;    // (3)
```

Returns an iterator to the place before the first element, the end of the reverse order. It is not dereferenced. An `iterator` is two raw pointers, one into the keys and one into the
values; `*it` is a pair of references to the key and the value.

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
    flat_multimap<int, int> m = {{2, 2}, {1, 1}, {1, 5}, {3, 3}};
    println("{}", m.rend() - m.rbegin());
    println("{}", std::prev(m.rend())->first);
}
```

Output:

```text
4
1
```

## See also

- [rbegin, crbegin](rbegin.md): a reverse iterator to the beginning
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
