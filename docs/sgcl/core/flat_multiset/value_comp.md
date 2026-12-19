[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::value_comp

```cpp
value_compare value_comp() const noexcept(std::is_nothrow_copy_constructible_v<key_compare>);
```

Returns the function that compares two elements: for a set, an element is its key, so it is `key_comp()`.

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
    println("{}", s.value_comp()(1, 2));
}
```

Output:

```text
true
```

## See also

- [key_comp](key_comp.md): the function that orders the keys
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
