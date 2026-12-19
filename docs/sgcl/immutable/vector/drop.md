[sgcl](../../README.md) › [immutable](../README.md) › [vector](README.md)

# sgcl::immutable::vector\<T\>::drop

```cpp
vector drop(size_type n) const noexcept(std::is_nothrow_copy_constructible_v<T>);
```

Returns the vector without its first `n` elements, empty when `n >= size()`; this vector is unchanged. The path to the
element at `n` is copied with the nodes before it left out and the leaf it falls in cut there; the branches on the
path become relaxed (their first child is no longer full), every subtree after the path is shared.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the number of elements left out |

## Return value

The vector of the last `size() - min(n, size())` elements.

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
    println("{} {} {}", v.drop(2), v.drop(0), v.drop(9));
}
```

Output:

```text
[3, 4, 5] [1, 2, 3, 4, 5] []
```

## See also

- [take](take.md): the first elements
- [subrange](subrange.md): elements from a position
- [erase](erase.md): the vector without some elements
- [sgcl::immutable::vector\<T\>](README.md)
