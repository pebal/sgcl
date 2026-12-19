[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::key_comp

```cpp
key_compare key_comp() const noexcept(std::is_nothrow_copy_constructible_v<key_compare>);
```

Returns the function that orders the keys: a copy of the comparator the set was made with.

## Parameters

None.

## Return value

A copy of the comparator.

## Complexity

Constant.

## Exceptions

What the copy constructor of `Compare` throws; none when it is noexcept.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multiset<int> s;
    auto less = s.key_comp();
    println("{} {}", less(1, 2), less(2, 1));
}
```

Output:

```text
true false
```

## See also

- [value_comp](value_comp.md): the function that compares the elements
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
