[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::rend, crend

```cpp
reverse_iterator rend() noexcept;                 // (1)
const_reverse_iterator rend() const noexcept;     // (2)
const_reverse_iterator crend() const noexcept;    // (3)
```

A reverse iterator past the first element.

## Parameters

None.

## Return value

The iterator.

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
    println("{}", *(v.rend() - 1));
}
```

Output:

```text
1
```

## See also

- [rbegin](rbegin.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
