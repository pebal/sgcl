[sgcl](../../README.md) › [math](../README.md) › [eigen](README.md)

# sgcl::math::eigen::vectors

```cpp
mdslice<const complex<double>, 2> vectors() const noexcept;
```

The eigenvectors as an n × n view of complex numbers: column j is the eigenvector of `values()[j]`, A vⱼ = λⱼ vⱼ, of
unit 2-norm with its largest component real (dgeev's convention; the vectors of a conjugate pair are conjugates). The
view holds the decomposition's buffer, so it stays valid while it lives. Empty when the decomposition was made without
vectors. A defective matrix has columns that are nearly parallel.

## Parameters

None.

## Return value

The view.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{2, 0}, {1, 3}};
    math::eigen e(a);
    mdslice<const math::complex<double>, 2> v = e.vectors();
    for (int j : range(2)) {
        println("{:.6f}: {:.6f} {:.6f}", e.values()[j].real(), v(0, j).real(), v(1, j).real());
    }
}
```

Output:

```text
2.000000: 0.707107 -0.707107
3.000000: -0.000000 1.000000
```

## See also

- [values](values.md)
- [eigen](README.md)
