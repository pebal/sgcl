[sgcl](../../README.md) › [math](../README.md) › [cholesky](README.md)

# sgcl::math::cholesky::cholesky

```cpp
explicit cholesky(const mdslice<const double, 2>& a);
```

Factors A = L Lᵀ, reading A's lower triangle. Each pivot is the diagonal entry less the squares of the row's part of
L; at the first that is not above zero the factorization stops and [ok](ok.md) is false.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the symmetric matrix, its lower triangle read |

## Complexity

n³/3 floating-point operations ([README](README.md#how-it-works)).

## Exceptions

- `invalid_argument` when `a` is not square.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    // the upper triangle is never read
    math::matrix a = {{4, std::nan("")}, {2, 3}};
    math::cholesky f(a);
    println("{} {}", f.ok(), f.l().to_string());
}
```

Output:

```text
true [[2, 0], [1, 1.4142135623730951]]
```

## See also

- [ok](ok.md)
- [cholesky](README.md)
