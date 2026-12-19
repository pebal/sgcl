[sgcl](../../README.md) › [immutable](../README.md) › [vector](README.md)

# sgcl::immutable::vector\<T\>::take

```cpp
vector take(size_type n) const noexcept(std::is_nothrow_copy_constructible_v<T>);
```

Returns the first `n` elements, all of them when `n >= size()`; this vector is unchanged. The path to the element at
`n - 1` is copied with the nodes past it left out, and the leaf it falls in, cut there, is the new tail. A vector
built by `push_back` stays a regular trie: its prefix is one.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the number of elements kept |

## Return value

The vector of the first `min(n, size())` elements.

## Complexity

Logarithmic in `size()`: the path to the cut and a leaf of 32 elements at most.

## Exceptions

What the copy constructor of `T` throws (the leaf cut); none when it is noexcept. This vector is unchanged.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::vector<int> v = {1, 2, 3, 4, 5};
    println("{} {} {}", v.take(2), v.take(0), v.take(9));
}
```

Output:

```text
[1, 2] [] [1, 2, 3, 4, 5]
```

## See also

- [drop](drop.md): the vector without its first elements
- [subrange](subrange.md): elements from a position
- [pop_back](pop_back.md): the vector without its last element
- [sgcl::immutable::vector\<T\>](README.md)
