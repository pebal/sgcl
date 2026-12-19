[sgcl](../../README.md) › [core](../README.md) › [flat_map](README.md)

# sgcl::flat_map\<Key, T, Compare\>::rbegin, crbegin

```cpp
reverse_iterator rbegin() noexcept;                 // (1)
const_reverse_iterator rbegin() const noexcept;     // (2)
const_reverse_iterator crbegin() const noexcept;    // (3)
```

Returns an iterator to the last element, the first of the reverse order. An `iterator` is two raw pointers, one into the keys and one into the
values; `*it` is a pair of references to the key and the value.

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
    flat_map<int, int> m = {{2, 2}, {1, 1}, {3, 3}};
    for (auto it = m.rbegin(); it != m.rend(); ++it) {
        println("{} {}", it->first, it->second);
    }
}
```

Output:

```text
3 3
2 2
1 1
```

## See also

- [rend, crend](rend.md): a reverse iterator to the end
- [sgcl::flat_map\<Key, T, Compare\>](README.md)
