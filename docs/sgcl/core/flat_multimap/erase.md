[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::erase

```cpp
iterator erase(iterator pos) noexcept(/* see below */);                                 // (1)
iterator erase(const_iterator pos) noexcept(/* see below */);                           // (2)
iterator erase(const_iterator first, const_iterator last) noexcept(/* see below */);    // (3)
size_type erase(const key_type& key) noexcept(/* see below */);                         // (4)
template<class K> size_type erase(K&& key) noexcept(/* see below */);                   // (5)
```

Erases elements: the keys and the values after them move down to close the gap.

1–2. Erases the element at `pos`, which is not `end()`.
3. Erases the elements of the range `[first, last)`.
4. Erases every element under `key`.
5. As (4), with a key of another type; takes part only when `Compare` declares `is_transparent` and `K` converts
   to neither iterator.

- (4–5) A key of the map's own (`m.erase(m.begin()->first)`) is read before the element is destroyed.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the element to erase |
| `first`, `last` | the range of the elements to erase |
| `key` | the key of the elements to erase |

## Return value

- (1–3) An iterator to the element after the last one erased, or [end()](end.md).
- (4–5) The number of elements erased.

## Complexity

Linear in the number of elements after the ones erased (they move down), plus a binary search for
a key.

## Exceptions

- (1–4) None when the move assignments of `Key` and `T` are noexcept; else what they throw.
- (5) The same, and what the calls of `Compare` with a `K` throw.

When a move assignment throws, the elements are left valid but in an unspecified order of the moved ones.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<int, string> m = {{1, "a"}, {2, "b"}, {2, "x"}, {3, "c"}, {4, "d"}};
    auto it = m.erase(m.begin());
    println("{} {}", it->first, m.erase(2));
    m.erase(m.begin() + 1, m.end());
    println("{}", m);
}
```

Output:

```text
3 2
{3: "c"}
```

## See also

- [clear](clear.md): destroys every element
- [erase_if](erase_if.md): erases every element satisfying a predicate
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
