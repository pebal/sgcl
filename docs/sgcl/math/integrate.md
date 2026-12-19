[sgcl](../README.md) › [math](README.md)

# sgcl::math::integrate

```cpp
expected<integral, error> integrate(const function<double(double)>& f, double a, double b,
                                    const quad_options& o = {});
```

The integral of f from a to b by adaptive Gauss–Kronrod quadrature, scipy's `quad` (QUADPACK's QAGS): smooth
integrands in a few dozen calls, integrable singularities at an end such as 1/√x by extrapolation, and infinite
bounds by a change of variable. b below a gives the negated integral; a equal to b gives 0. The header is
`sgcl/math/integrate.h`.

## How it works

The 21-point Kronrod rule (with the 10-point Gauss rule inside it for the error) is applied to [a, b], then the piece
of the largest estimated error is bisected again and again, the pieces kept in a heap of at most `max_intervals`
entries of 40 bytes, grown by doubling as the bisections need it (up to three times that while it is reallocated).
Each piece's error is the Kronrod–Gauss difference scaled as QUADPACK scales it, at least 50ε of the piece's
absolute integral. Each time the bisection reaches a new depth the total is fed to Wynn's ε-algorithm (over the last
50 totals), which converges where an end-point singularity slows the plain sums. An infinite end is mapped to a
finite one: x = a + t/(1 − t) over [0, 1), and x = t/(1 − t²) over (−1, 1) when both are infinite. 21 calls of f
first and 42 a bisection.

[integrate_singular](integrate_singular.md) is the better choice for an integrand singular at an end of a finite
interval, such as ln x or x^(−0.9): its nodes crowd at the ends at a double exponential rate.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the integrand |
| `a`, `b` | the bounds, finite or infinite |
| `o` | the tolerances and the bound on the pieces ([quad_options](quad_options.md)) |

## Return value

The [integral](integral.md), or a [math::error](error/README.md), its code and its message:

- `not_finite`, `"integrate: a NaN bound"`;
- `not_finite`, `"integrate: the function gave NaN or infinity"`;
- `limit_reached`, `"integrate: max_intervals reached before the tolerance"` (with `" (extrapolated)"` when the
  extrapolation was closer);
- `no_convergence`, `"integrate: an interval too small to bisect before the tolerance"`.

## Complexity

At most 21 + 42 · `max_intervals` calls of f; O(log `max_intervals`) work a bisection beside them, and O(50²) at each
new depth for the extrapolation.

## Exceptions

What `f` throws, passed on; nothing is left behind.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    auto gauss = math::integrate([](double x) { return std::exp(-x * x); }, -INFINITY, INFINITY);
    println("{:.15f} {:.15f}", gauss->value, std::sqrt(3.141592653589793));
    auto root = math::integrate([](double x) { return 1 / std::sqrt(x); }, 0, 1);
    println("{:.12f} {}", root->value, root->evaluations);
}
```

Output:

```text
1.772453850905516 1.772453850905516
2.000000000000 315
```

## See also

- [integrate_singular](integrate_singular.md)
- [integral](integral.md), [quad_options](quad_options.md)
- [README: math](README.md)
