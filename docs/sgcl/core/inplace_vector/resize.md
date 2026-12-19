[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::resize

```cpp
void resize(size_type n);                    // (1)
void resize(size_type n, const T& value);    // (2)
```

Changes the number of elements to `n`: the last ones destroyed, or new ones made at the end.

1. New elements made by `T()`.
2. New elements copies of `value`.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the new number of elements, at most `N` |
| `value` | the value of the new elements |

## Return value

None.

## Complexity

Linear in the difference of the sizes.

## Exceptions

- `bad_alloc` when `n > N`, before anything changes.
- What the constructor or the copy of `T` throws; the elements made before it stay.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 6> v = {1, 2};
    v.resize(4);
    println("{}", v);
    v.resize(5, 7);
    println("{}", v);
    v.resize(1);
    println("{}", v);
}
```

Output:

```text
[1, 2, 0, 0]
[1, 2, 0, 0, 7]
[1]
```

## See also

- [clear](clear.md)
- [capacity](capacity.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
