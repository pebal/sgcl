[sgcl](../../README.md) › [math](../README.md) › [qr](README.md)

# sgcl::math::qr::qr

```cpp
explicit qr(const mdslice<const double, 2>& a, bool pivoting = false);
```

Factors A P = Q R by Householder reflections, min(m, n) of them. With `pivoting`, before each reflection the
remaining column of the largest norm is swapped to the front, so |R(0, 0)| ≥ |R(1, 1)| ≥ … and a rank-deficient A has
a tail of small diagonal entries.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the m × n matrix, any shape |
| `pivoting` | whether the columns are reordered (P); false by default |

## Complexity

2mn² − 2n³/3 floating-point operations for m ≥ n (2nm² − 2m³/3 for m < n), and with pivoting O(mn) more for the
norms.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 10, 2}, {1, 20, 2}, {1, 30, 2}};
    math::qr plain(a);
    math::qr pivoted(a, true);
    println("{}", plain.r().to_string());
    println("{}", pivoted.permutation());
    println("{} {}", plain.rank(), pivoted.rank());
}
```

Output:

```text
[[-1.7320508075688774, -34.64101615137754, -3.464101615137755], [0, -14.142135623730956, -2.8383504412071157e-16], [0, 0, -1.6387223912854203e-16]]
[1, 2, 0]
2 2
```

## See also

- [rank](rank.md)
- [qr](README.md)
