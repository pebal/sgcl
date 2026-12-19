[sgcl](../../README.md) › [math](../README.md) › [lu](README.md)

# sgcl::math::lu::inverse

```cpp
expected<matrix, error> inverse() const;
```

A⁻¹, the matrix of the solutions of A X = I: the permuted identity solved in place by the two triangular factors. A
system is solved with [solve](solve.md), not with the inverse: it costs a third of the work and loses less to
rounding.

## Parameters

None.

## Return value

A⁻¹, or a [math::error](../error/README.md) of the code `singular`, its message
`"lu::inverse: the matrix is singular"`.

## Complexity

2n³ floating-point operations beyond the factorization.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{4, 7}, {2, 6}};
    auto inv = math::lu(a).inverse();
    println("{}", inv->to_string());
    println("{}", (a * *inv).to_string());
}
```

Output:

```text
[[0.6, -0.7000000000000001], [-0.2, 0.4]]
[[0.9999999999999998, -1.1102230246251565e-16], [-1.1102230246251565e-16, 1]]
```

## See also

- [inverse](../inverse.md): the one-line form
- [lu](README.md)
