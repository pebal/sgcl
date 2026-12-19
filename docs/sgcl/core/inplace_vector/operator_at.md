[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::operator[]

```cpp
reference operator[](size_type pos) noexcept;                // (1)
const_reference operator[](size_type pos) const noexcept;    // (2)
```

The element at `pos`, not checked: `pos` must be below `size()` (a debug build stops otherwise).

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the position |

## Return value

A reference to the element.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 4> v = {10, 20};
    v[0] += 5;
    println("{} {}", v[0], v[1]);
}
```

Output:

```text
15 20
```

## See also

- [at](at.md): checked
- [sgcl::inplace_vector\<T, N\>](README.md)
