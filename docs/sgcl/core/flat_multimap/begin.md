[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::begin, cbegin

```cpp
iterator begin() noexcept;                 // (1)
const_iterator begin() const noexcept;     // (2)
const_iterator cbegin() const noexcept;    // (3)
```

Returns an iterator to the first element. An `iterator` is two raw pointers, one into the keys and one into the
values; `*it` is a pair of references to the key and the value.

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
    flat_multimap<int, int> m = {{2, 2}, {1, 1}, {1, 5}, {3, 3}};
    for (auto it = m.begin(); it != m.end(); ++it) {
        it->second *= 10;
    }
    println("{}", m);
}
```

Output:

```text
{1: 10, 1: 50, 2: 20, 3: 30}
```

## See also

- [end, cend](end.md): an iterator to the end
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
