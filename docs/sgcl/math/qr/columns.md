[sgcl](../../README.md) › [math](../README.md) › [qr](README.md)

# sgcl::math::qr::columns

```cpp
size_t columns() const noexcept;
```

n, the columns of the matrix factored: the unknowns of [solve](solve.md).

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
    math::qr f(math::matrix(2, 7));
    println("{}", f.columns());
}
```

Output:

```text
7
```

## See also

- [rows](rows.md)
- [qr](README.md)
