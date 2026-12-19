[sgcl](../../README.md) › [immutable](../README.md) › [vector](README.md)

# sgcl::immutable::vector\<T\>::erase

```cpp
vector erase(size_type pos) const;                      // (1)
vector erase(size_type first, size_type last) const;    // (2)
```

Returns the vector without some of its elements; this vector is unchanged.

1. Without the element at `pos`. Inside the tail, a tail one element shorter (or the last element popped); in the
   trie, the path to the leaf is copied as a B-tree erases: the leaf one element shorter, and, when it is left less
   than half full, merged with a neighbour, or the two shared out again when they do not fit in one.
2. Without the elements `[first, last)`: the vector cut at both ends of the range and joined
   (`take(first).concat(drop(last))`); this vector itself when the range is empty.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the position of the element to erase |
| `first`, `last` | the range of the elements to erase |

## Return value

The new vector, one element shorter (1), or `last - first` elements shorter (2).

## Complexity

- (1) Logarithmic in `size()`: one path and one or two leaves of 32 elements at most.
- (2) Logarithmic in `size()`: two cuts and a join.

## Exceptions

- `out_of_range` when `pos >= size()` (1), or `first > last` or `last > size()` (2).
- What the copy constructor of `T` throws.

This vector is unchanged; no vector is made.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::vector<int> v = {1, 2, 3, 4, 5};
    println("{} {} {}", v.erase(0), v.erase(1, 4), v);
}
```

Output:

```text
[2, 3, 4, 5] [1, 5] [1, 2, 3, 4, 5]
```

## See also

- [insert](insert.md): the vector with new elements
- [pop_back](pop_back.md): the vector without its last element
- [drop](drop.md), [take](take.md): the vector cut
- [sgcl::immutable::vector\<T\>](README.md)
