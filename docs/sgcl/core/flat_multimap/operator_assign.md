[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::operator=

```cpp
flat_multimap& operator=(const flat_multimap& other);                                                        // (1)
flat_multimap& operator=(flat_multimap&& other) noexcept(std::is_nothrow_move_assignable_v<key_compare>);    // (2)
flat_multimap& operator=(std::initializer_list<value_type> ilist);                                           // (3)
```

Replaces the contents.

1. With a copy of `other`, its vectors copied element by element, and its comparator.
2. With the vectors of `other`, taken over; `other` is empty after.
3. With the elements of `ilist`, sorted as the constructor sorts them.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the map to copy or take the contents of |
| `ilist` | the elements |

## Return value

`*this`.

## Complexity

- (1) Linear in the sizes of both.
- (2) Linear in the size of this map (its elements destroyed).
- (3) *n* log *n* comparisons for *n* elements, linear when they come sorted.

## Exceptions

- (1) What the copy of an element throws.
- (2) What the move assignment of `Compare` throws; none when it is noexcept.
- (3) What the copy or the move of an element throws; the map is left empty then.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<int, string> a = {{2, "b"}, {1, "a"}};
    flat_multimap<int, string> b;
    b = a;
    a = {{9, "z"}, {8, "y"}, {9, "x"}};
    println("{} {}", a, b);
    b = std::move(a);
    println("{} {}", a.size(), b);
}
```

Output:

```text
{8: "y", 9: "z", 9: "x"} {1: "a", 2: "b"}
0 {8: "y", 9: "z", 9: "x"}
```

## See also

- [(constructor)](flat_multimap.md): constructs the map
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
