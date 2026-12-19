[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::back

```cpp
reference back() noexcept;                // (1)
const_reference back() const noexcept;    // (2)
```

The last element; the vector must not be empty (a debug build stops otherwise).

## Parameters

None.

## Return value

A reference to the last element.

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
    v.back() *= 10;
    println("{}", v);
}
```

Output:

```text
[3, 40]
```

## See also

- [front](front.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
