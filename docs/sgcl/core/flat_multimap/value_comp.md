[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::value_comp

```cpp
value_compare value_comp() const noexcept(std::is_nothrow_copy_constructible_v<key_compare>);
```

Returns the function that compares two elements by their keys with the comparator: `value_comp()(a, b)` is
`key_comp()(a.first, b.first)`, taking the elements as `const_reference`, the pairs of references the iterators give.

## Parameters

None.

## Return value

A `value_compare` holding a copy of the comparator.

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
    flat_multimap<int, string> m = {{1, "a"}, {2, "b"}};
    auto less = m.value_comp();
    println("{}", less(*m.begin(), *(m.begin() + 1)));
}
```

Output:

```text
true
```

## See also

- [key_comp](key_comp.md): the function that orders the keys
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
