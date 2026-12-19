[sgcl](../README.md) › [math](README.md)

# sgcl::math::solve

```cpp
expected<vector<double>, error> solve(const mdslice<const double, 2>& a, span<const double> b);
```

x of A x = b for a square A, in one line: the [lu](lu/README.md) factorization with partial pivoting and its
[solve](lu/solve.md), numpy's `linalg.solve`. A program that solves for several right-hand sides makes the `lu` once
and keeps it. The header is `sgcl/math/linalg.h`.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the square matrix |
| `b` | the right-hand side, of A's order |

## Return value

x, or a [math::error](error/README.md) of the code `singular`, its message `"lu::solve: the matrix is singular"`,
when a pivot is exactly zero. A matrix singular only to working precision gives a solution as large as its
condition: [lu::rcond](lu/rcond.md) says how far to trust it.

## Complexity

2n³/3 + 2n² floating-point operations.

## Exceptions

- `invalid_argument` when `a` is not square or `b` not of its order.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // 2x + y = 3, x + 3y = 5
    math::matrix a = {{2, 1}, {1, 3}};
    vector<double> b = {3, 5};
    println("{}", math::solve(a, b).value());
}
```

Output:

```text
[0.8, 1.4]
```

## See also

- [lu](lu/README.md)
- [least_squares](least_squares.md): more equations than unknowns
- [README: math](README.md)
