[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::erase

```cpp
iterator erase(const_iterator pos) noexcept(std::is_nothrow_move_assignable_v<Key>);                           // (1)
iterator erase(const_iterator first, const_iterator last) noexcept(std::is_nothrow_move_assignable_v<Key>);    // (2)
size_type erase(const key_type& key) noexcept(std::is_nothrow_move_assignable_v<Key>);                         // (3)
template<class K> size_type erase(K&& key) noexcept(/* see below */);                                          // (4)
```

Erases elements: the keys after them move down to close the gap.

1. Erases the key at `pos`, which is not `end()`.
2. Erases the keys of the range `[first, last)`.
3. Erases every key equal to `key`.
4. As (3), with a key of another type; takes part only when `Compare` declares `is_transparent` and `K` does not
   convert to the iterator.

- (3–4) A key of the set's own (`s.erase(*s.begin())`) is read before it is destroyed.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the element to erase |
| `first`, `last` | the range of the elements to erase |
| `key` | the key of the elements to erase |

## Return value

- (1–2) An iterator to the key after the last one erased, or [end()](end.md).
- (3–4) The number of keys erased.

## Complexity

Linear in the number of elements after the ones erased (they move down), plus a binary search for
a key.

## Exceptions

- (1–3) What the move assignment of `Key` throws; none when it is noexcept.
- (4) The same, and what the calls of `Compare` with a `K` throw.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multiset<int> s = {1, 2, 2, 3, 4};
    auto it = s.erase(s.begin());
    println("{} {}", *it, s.erase(2));
    s.erase(s.begin() + 1, s.end());
    println("{}", s);
}
```

Output:

```text
3 2
{3}
```

## See also

- [clear](clear.md): destroys every element
- [erase_if](erase_if.md): erases every element satisfying a predicate
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
