[sgcl](../README.md) › [math](README.md)

# sgcl::math::gamma_p

```cpp
double gamma_p(double a, double x) noexcept;
```

The regularized lower incomplete gamma function P(a, x) = γ(a, x) / Γ(a), for a > 0 and x ≥ 0: the probability that a
gamma variable of shape a is below x, the distribution function of [gamma_dist](gamma_dist.md),
[chi_squared](chi_squared.md) and, at whole a, of the [poisson](poisson.md) counts. scipy's `gammainc`. Outside the
domain, or for NaN, NaN; P(a, 0) is 0 and P(a, ∞) is 1. The header is `sgcl/math/special.h`.

Accuracy (against mpmath at 50 digits, shapes 1e-300 … 1e10): the smaller of P and Q = 1 − P is within 1e-14 +
4ε·|ln F| + 4ε·κ relative, κ = x f(x) / F the condition of F at x (what one ulp of x moves it by; f the density), the
larger within 2e-15 + 4ε·x f(x) absolute. Where P is near 1, the small number is [gamma_q](gamma_q.md), computed on its
own.

## How it works

The power series of γ for x below a + 1; the continued fraction of Γ(a, x) (DLMF 8.9.2) above, by the recurrence of
its convergents rescaled by powers of two; Temme's uniform expansion for a ≥ 20 near the transition (|η| ≤ 1.2), where
the series and the fraction would need about √a terms; for a < 1, forms in x^a / Γ(1 + a) − 1 that keep Q relative.
The factor x^a e^−x / Γ(a) is formed by Stirling's correction and ln(1 + t) − t, so a large a costs no digits. No
allocation; about 100 ns a call in the library's benchmark; every series and fraction is bounded (a fraction that has
not converged in 100 000 rounds gives NaN, a cap never reached where the library uses it).

## Parameters

| Parameter | Description |
|---|---|
| `a` | the shape, above 0 |
| `x` | the point, at or above 0 |

## Return value

P(a, x).

## Complexity

Constant: bounded by the cap of its series and fractions, in practice tens of terms.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{:.15f}", math::gamma_p(1, 1));      // 1 - e^-1
    println("{:.15f}", math::gamma_p(2.5, 2.5));
    println("{:.6e}", math::gamma_p(1e4, 9e3));   // far in the lower tail
}
```

Output:

```text
0.632120558828558
0.584119813004492
2.073299e-25
```

## See also

- [gamma_q](gamma_q.md): the upper tail
- [gamma_p_inv](gamma_p_inv.md): the inverse in x
- [README: math](README.md)
