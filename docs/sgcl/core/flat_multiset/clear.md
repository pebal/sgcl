[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::clear

```cpp
void clear() noexcept;
```

Destroys every element. The vector keeps its capacity, as `vector::clear` does.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the size of the set: the destructors of the elements.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multiset<int> s = {1, 2};
    s.clear();
    println("{} {}", s.size(), s);
}
```

Output:

```text
0 {}
```

## See also

- [erase](erase.md): erases elements
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
