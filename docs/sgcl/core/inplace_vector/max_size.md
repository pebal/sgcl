[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::max_size

```cpp
static constexpr size_type max_size() noexcept;
```

The largest number of elements: `N`.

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
    println("{}", inplace_vector<double, 16>::max_size());
}
```

Output:

```text
16
```

## See also

- [capacity](capacity.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
