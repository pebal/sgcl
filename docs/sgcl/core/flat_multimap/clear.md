[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::clear

```cpp
void clear() noexcept;
```

Destroys every element. The vectors keep their capacity, as `vector::clear` does.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the size of the map: the destructors of the elements.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<int, string> s = {{1, "a"}, {2, "b"}};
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
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
