[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::swap (sgcl::inplace_vector)

```cpp
friend void swap(inplace_vector& a, inplace_vector& b) noexcept(noexcept(a.swap(b)));
```

Exchanges the elements of `a` and `b`, as `a.swap(b)`; found by the arguments' type.

## Parameters

| Parameter | Description |
|---|---|
| `a, b` | the vectors |

## Return value

None.

## Complexity

Linear in the larger size.

## Exceptions

What `a.swap(b)` throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 4> a = {1};
    inplace_vector<int, 4> b = {2, 3};
    swap(a, b);
    println("{} {}", a, b);
}
```

Output:

```text
[2, 3] [1]
```

## See also

- [swap](swap.md): the member
- [sgcl::inplace_vector\<T, N\>](README.md)
