[sgcl](../../README.md) › [math](../README.md) › [lu](README.md)

# sgcl::math::lu::determinant

```cpp
double determinant() const noexcept;
```

det A: the product of U's diagonal, negated when the permutation is odd. 0 for a [singular](singular.md)
factorization, 1 for 0 × 0. The product is taken as it comes, so a large matrix's determinant overflows to infinity
or underflows to zero as a product of n numbers does; its logarithm is the sum of the logarithms of the diagonal of
[factors](factors.md).

## Parameters

None.

## Return value

The determinant.

## Complexity

Linear in n.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::lu f(math::matrix{{0, 2}, {3, 1}});
    println("{}", f.determinant());
    println("{}", math::lu(math::matrix::identity(3) * 1e200).determinant());
}
```

Output:

```text
-6
inf
```

## See also

- [determinant](../determinant.md): the one-line form
- [lu](README.md)
