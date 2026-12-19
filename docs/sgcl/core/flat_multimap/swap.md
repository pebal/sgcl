[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::swap

```cpp
void swap(flat_multimap& other) noexcept(std::is_nothrow_swappable_v<key_compare>);
```

Exchanges the contents of the map and `other`, the comparators with them: the vectors are exchanged, not
their elements.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the map to exchange the contents with |

## Return value

None.

## Complexity

Constant.

## Exceptions

What the swap of `Compare` throws; none when it is noexcept.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<int, string> a = {{1, "a"}, {2, "b"}};
    flat_multimap<int, string> b = {{3, "c"}};
    a.swap(b);
    println("{} {}", a, b);
}
```

Output:

```text
{3: "c"} {1: "a", 2: "b"}
```

## See also

- [swap](swap.md) (the non-member) swaps two maps
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
