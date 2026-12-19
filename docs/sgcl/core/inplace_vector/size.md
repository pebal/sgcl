[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::size

```cpp
size_type size() const noexcept;
```

The number of elements, from 0 to `N`.

## Parameters

None.

## Return value

The number of elements.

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
    inplace_vector<int, 4> v = {1, 2};
    println("{} of {}", v.size(), v.capacity());
}
```

Output:

```text
2 of 4
```

## See also

- [capacity](capacity.md)
- [empty](empty.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
