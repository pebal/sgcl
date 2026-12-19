[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::data

```cpp
T* data() noexcept;                // (1)
const T* data() const noexcept;    // (2)
```

The elements as a plain pointer: they lie inside the vector, `size()` of them from it. `nullptr` for `N == 0`.

## Parameters

None.

## Return value

The pointer to the first element.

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
    inplace_vector<int, 4> v = {1, 2, 3};
    int* p = v.data();
    p[2] = 30;
    println("{} {}", v, v.data() == &v[0]);
}
```

Output:

```text
[1, 2, 30] true
```

## See also

- [as_span](as_span.md): the elements as a span
- [sgcl::inplace_vector\<T, N\>](README.md)
