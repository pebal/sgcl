[sgcl](../../README.md) › [immutable](../README.md) › [vector](README.md)

# sgcl::immutable::vector\<T\>::insert

```cpp
vector insert(size_type pos, const T& value) const;          // (1)
vector insert(size_type pos, T&& value) const;               // (2)
vector insert(size_type pos, const vector& values) const;    // (3)
```

Returns the vector with new elements before the element at `pos` (at the end when `pos == size()`); this vector is
unchanged.

1. A copy of `value`. Inside the tail, a tail one element longer while it has room; in the trie, the path to the
   leaf is copied as a B-tree inserts: the leaf one element longer or, full, split into two of 17 and 16, a branch
   that then has 33 children split as well (the root's split adds a level). The branches on the path become relaxed.
2. As (1), `value` moved.
3. The elements of `values`, in their order: the vector cut at `pos` and joined around them
   (`take(pos).concat(values).concat(drop(pos))`), every subtree of `values` shared.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the position the new elements go before |
| `value` | the value of the new element |
| `values` | the vector whose elements are inserted; `*this` itself is allowed |

## Return value

The new vector, one element longer (1–2), or `values.size()` elements longer (3).

## Complexity

- (1–2) Logarithmic in `size()`: one path and a leaf of 32 elements at most (two when a leaf is split).
- (3) Logarithmic in the sizes: two cuts and two joins.

## Exceptions

- `out_of_range` when `pos > size()`.
- `length_error` when the result would hold more than [max_size](max_size.md) elements: (1–2) on a vector of
  `max_size()` elements, (3) when `size() + values.size()` passes it, as when a vector of 2⁴⁶ elements is inserted
  into itself; checked once, after the position and before anything is made.
- What the copy or the move of `T` throws.

This vector is unchanged; no vector is made.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::vector<int> v = {1, 2, 4};
    auto w = v.insert(2, 3);
    println("{} {}", v, w);
    println("{}", w.insert(0, w));
}
```

Output:

```text
[1, 2, 4] [1, 2, 3, 4]
[1, 2, 3, 4, 1, 2, 3, 4]
```

## See also

- [push_front](push_front.md): the vector with an element before the first
- [erase](erase.md): the vector without some elements
- [concat](concat.md): two vectors joined
- [sgcl::immutable::vector\<T\>](README.md)
