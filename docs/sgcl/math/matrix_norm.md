[sgcl](../README.md) › [math](README.md)

# sgcl::math::matrix_norm

```cpp
#include <sgcl/math/linalg.h>   // or <sgcl/math.h>

namespace sgcl::math {
    enum class matrix_norm : uint8_t {
        frobenius,
        one,
        infinity,
        spectral
    };
}
```

Which norm of a matrix [norm](norm.md) takes: numpy's `norm(a, 'fro')`, `norm(a, 1)`, `norm(a, inf)` and
`norm(a, 2)`.

| Value | Description |
|---|---|
| `frobenius` | the square root of the sum of the squares of the elements, the default |
| `one` | the largest sum of a column's absolute values, the norm the 1-norm of vectors induces |
| `infinity` | the largest sum of a row's absolute values, the norm the ∞-norm of vectors induces |
| `spectral` | the largest singular value, the norm the 2-norm of vectors induces; an SVD |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2}, {3, 4}};
    for (auto kind : {math::matrix_norm::frobenius, math::matrix_norm::one,
                      math::matrix_norm::infinity, math::matrix_norm::spectral}) {
        println("{:.6f}", math::norm(a, kind));
    }
}
```

Output:

```text
5.477226
6.000000
7.000000
5.464986
```

## See also

- [norm](norm.md)
- [README: math](README.md)
