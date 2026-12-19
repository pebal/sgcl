[sgcl](../../README.md) › [math](../README.md) › [qr](README.md)

# sgcl::math::qr::rows

```cpp
size_t rows() const noexcept;
```

m, the rows of the matrix factored: the length of a right-hand side of [solve](solve.md).

## Parameters

None.

## Return value

m.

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
    math::qr f(math::matrix(5, 3));
    println("{} {}", f.rows(), f.columns());
}
```

Output:

```text
5 3
```

## See also

- [columns](columns.md)
- [qr](README.md)
