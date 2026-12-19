[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::front

```cpp
reference front() noexcept;                // (1)
const_reference front() const noexcept;    // (2)
```

The first element; the vector must not be empty (a debug build stops otherwise).

## Parameters

None.

## Return value

A reference to the first element.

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
    inplace_vector<int, 4> v = {3, 4};
    v.front() = 1;
    println("{}", v);
}
```

Output:

```text
[1, 4]
```

## See also

- [back](back.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
