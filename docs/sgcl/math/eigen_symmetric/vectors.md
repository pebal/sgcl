[sgcl](../../README.md) › [math](../README.md) › [eigen_symmetric](README.md)

# sgcl::math::eigen_symmetric::vectors

```cpp
const matrix& vectors() const noexcept;
```

Q, n × n with orthonormal columns: column j is the unit eigenvector of `values()[j]`, A qⱼ = λⱼ qⱼ, and A = Q Λ Qᵀ.
An eigenvector's sign is arbitrary; for a repeated value any orthonormal basis of its space is an answer. 0 × 0 when
the decomposition was made without vectors.

## Parameters

None.

## Return value

Q, alive while the decomposition is.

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
    math::matrix a = {{2, 1}, {1, 2}};
    math::eigen_symmetric e(a);
    const math::matrix& q = e.vectors();
    vector<double> q1 = {q(0, 1), q(1, 1)};
    vector<double> aq = a * q1;
    println("{:.6f} {:.6f}, {:.6f}", aq[0] / q1[0], aq[1] / q1[1], e.values()[1]);
}
```

Output:

```text
3.000000 3.000000, 3.000000
```

## See also

- [values](values.md)
- [eigen_symmetric](README.md)
