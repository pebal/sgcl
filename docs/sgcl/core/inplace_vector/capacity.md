[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::capacity

```cpp
static constexpr size_type capacity() noexcept;
```

The room for elements: `N`, inside the object, whatever the size.

## Parameters

None.

## Return value

`N`.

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
    inplace_vector<int, 3> v = {1};
    println("{} {}", v.capacity(), sizeof v);
}
```

Output:

```text
3 16
```

## See also

- [size](size.md)
- [max_size](max_size.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
