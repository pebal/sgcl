[sgcl](../../README.md) › [core](../README.md) › [flat_set](README.md)

# sgcl::flat_set\<Key, Compare\>::swap

```cpp
void swap(flat_set& other) noexcept(std::is_nothrow_swappable_v<key_compare>);
```

Exchanges the contents of the set and `other`, the comparators with them: the vectors are exchanged, not
their elements.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the set to exchange the contents with |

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
    flat_set<int> a = {1, 2};
    flat_set<int> b = {3};
    a.swap(b);
    println("{} {}", a, b);
}
```

Output:

```text
{3} {1, 2}
```

## See also

- [swap](swap.md) (the non-member) swaps two sets
- [sgcl::flat_set\<Key, Compare\>](README.md)
