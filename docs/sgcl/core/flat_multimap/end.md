[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::end, cend

```cpp
iterator end() noexcept;                 // (1)
const_iterator end() const noexcept;     // (2)
const_iterator cend() const noexcept;    // (3)
```

Returns an iterator to the place after the last element. It is not dereferenced. An `iterator` is two raw pointers, one into the keys and one into the
values; `*it` is a pair of references to the key and the value.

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
    flat_multimap<int, int> m = {{2, 2}, {1, 1}, {1, 5}, {3, 3}};
    println("{}", m.end() - m.begin());
    println("{}", (m.end() - 1)->first);
}
```

Output:

```text
4
3
```

## See also

- [begin, cbegin](begin.md): an iterator to the beginning
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
