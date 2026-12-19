[sgcl](../README.md) › [math](README.md)

# sgcl::math::inverse

```cpp
expected<matrix, error> inverse(const mdslice<const double, 2>& a);
```

A⁻¹ in one line, by [lu](lu/README.md) and its [inverse](lu/inverse.md), numpy's `linalg.inv`. A system is solved
with [solve](solve.md), not with the inverse: a third of the work and less lost to rounding. The header is
`sgcl/math/linalg.h`.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the square matrix |

## Return value

A⁻¹, or a [math::error](error/README.md) of the code `singular`, its message `"lu::inverse: the matrix is singular"`.

## Complexity

2n³/3 + 2n³ floating-point operations.

## Exceptions

- `invalid_argument` when `a` is not square.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{}", math::inverse(math::matrix{{2, 0}, {0, 4}})->to_string());
    println("{}", math::inverse(math::matrix{{1, 2}, {2, 4}}).error().message());
}
```

Output:

```text
[[0.5, 0], [0, 0.25]]
lu::inverse: the matrix is singular
```

## See also

- [lu::inverse](lu/inverse.md)
- [svd::pinv](svd/pinv.md): the pseudo-inverse of any matrix
- [README: math](README.md)
