[sgcl](../README.md) › [math](README.md)

# sgcl::math::beta_inc

```cpp
double beta_inc(double a, double b, double x) noexcept;
```

The regularized incomplete beta function I_x(a, b) = B(x; a, b) / B(a, b), for a, b > 0 and x in [0, 1]: the
distribution function of [beta_dist](beta_dist.md), and through it of [student_t](student_t.md),
[fisher_f](fisher_f.md) and the [binomial](binomial.md) counts. scipy's `betainc`. Outside the domain, or for NaN,
NaN. The header is `sgcl/math/special.h`.

Accuracy (against mpmath at 50 digits): the smaller of I and 1 − I within 1e-14 + 4ε·|ln F| + 4ε·κ relative (κ the
condition of F at x), the larger within 2e-15 + 4ε·x f(x) absolute; with one shape at most 0.1 and the other below
10 the smaller may be the complement of the other side's, within 8ε absolute. Measured over shapes 1e-3 … 1e5, and
for two large shapes 1e5 … 1e30, where an exact x gives the smaller value within 1e-13 + 4ε·|ln F| — the binomial's
counts to 2^53.

## How it works

On the side of the mean where it converges, the continued fraction of DLMF 8.17.22 by the recurrence of its
convergents rescaled by powers of two, the other side by I_x(a, b) = 1 − I_(1−x)(b, a), refined from the last term
back where the result is above ½; for one large shape and one small, x near 1, a series in incomplete gamma
functions, where the fraction would cancel a·ε of its digits. For two large shapes (s + s²/l ≥ 1e5, s and l the
smaller and the larger) a uniform expansion in erfc derived for the library, no iteration: 0.4 to 5 µs a call. The
factor x^a y^b / B(a, b) is formed without cancellation for large shapes. No allocation; about 130 ns a call in
the library's benchmark. Every fraction is capped at 100 000 rounds (NaN, never reached by the paths chosen).

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the shapes, above 0 |
| `x` | the point, in [0, 1] |

## Return value

I_x(a, b).

## Complexity

Constant: bounded by the caps of its series and fractions.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{:.15f}", math::beta_inc(2, 3, 0.4));
    println("{:.15f}", math::beta_inc(0.5, 0.5, 0.5));
    println("{:.6e}", math::beta_inc(1e6, 1e6, 0.499));
}
```

Output:

```text
0.524800000000000
0.500000000000000
2.338849e-03
```

## See also

- [beta_inc_inv](beta_inc_inv.md)
- [log_beta](log_beta.md)
- [README: math](README.md)
