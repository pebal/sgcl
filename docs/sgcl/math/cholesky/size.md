[sgcl](../../README.md) › [math](../README.md) › [cholesky](README.md)

# sgcl::math::cholesky::size

```cpp
size_t size() const noexcept;
```

The order n of the matrix factored.

## Parameters

None.

## Return value

n.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{}", math::cholesky(math::matrix::identity(5)).size());
}
```

Output:

```text
5
```

## See also

- [cholesky](README.md)
