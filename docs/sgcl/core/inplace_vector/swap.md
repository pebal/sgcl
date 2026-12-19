[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::swap

```cpp
void swap(inplace_vector& other)
    noexcept(N == 0 || (std::is_nothrow_swappable_v<T> && std::is_nothrow_move_constructible_v<T>));
```

Exchanges the elements with `other`'s: the elements of both lie inside the vectors, so they are swapped one by one
and the longer one's rest moved over (a `vector` swaps its buffers instead).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the other vector |

## Return value

None.

## Complexity

Linear in the larger size.

## Exceptions

What the swap or the move of `T` throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 4> a = {1, 2, 3};
    inplace_vector<int, 4> b = {9};
    a.swap(b);
    println("{} {}", a, b);
}
```

Output:

```text
[9] [1, 2, 3]
```

## See also

- [swap](swap2.md): the non-member
- [sgcl::inplace_vector\<T, N\>](README.md)
