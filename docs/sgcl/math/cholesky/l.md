[sgcl](../../README.md) › [math](../README.md) › [cholesky](README.md)

# sgcl::math::cholesky::l

```cpp
const matrix& l() const noexcept;
```

The factor L, n × n, zeros above the diagonal: A = L Lᵀ. When not [ok](ok.md), the columns before the failed pivot
are whole — the factor of the leading block that is positive definite, and the rows below it — and every entry from
the failed column on is zero.

## Parameters

None.

## Return value

L, alive while the factorization is.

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
    math::cholesky f(math::matrix{{4, 2, 2}, {2, 2, 1}, {2, 1, -1}});
    println("{}", f.ok());
    println("{}", f.l().to_string());
}
```

Output:

```text
false
[[2, 0, 0], [1, 1, 0], [1, 0, 0]]
```

## See also

- [ok](ok.md)
- [cholesky](README.md)
