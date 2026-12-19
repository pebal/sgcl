[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::operator=

```cpp
flat_multiset& operator=(const flat_multiset& other);                                                        // (1)
flat_multiset& operator=(flat_multiset&& other) noexcept(std::is_nothrow_move_assignable_v<key_compare>);    // (2)
flat_multiset& operator=(std::initializer_list<value_type> ilist);                                           // (3)
```

Replaces the contents.

1. With a copy of `other`, its vectors copied element by element, and its comparator.
2. With the vectors of `other`, taken over; `other` is empty after.
3. With the elements of `ilist`, sorted as the constructor sorts them.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the set to copy or take the contents of |
| `ilist` | the elements |

## Return value

`*this`.

## Complexity

- (1) Linear in the sizes of both.
- (2) Linear in the size of this set (its elements destroyed).
- (3) *n* log *n* comparisons for *n* elements, linear when they come sorted.

## Exceptions

- (1) What the copy of an element throws.
- (2) What the move assignment of `Compare` throws; none when it is noexcept.
- (3) What the copy or the move of an element throws; the set is left empty then.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multiset<int> a = {2, 1};
    flat_multiset<int> b;
    b = a;
    a = {9, 8, 9};
    println("{} {}", a, b);
    b = std::move(a);
    println("{} {}", a.size(), b);
}
```

Output:

```text
{8, 9, 9} {1, 2}
0 {8, 9, 9}
```

## See also

- [(constructor)](flat_multiset.md): constructs the set
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
