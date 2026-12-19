[sgcl](../README.md) › [math](README.md)

# sgcl::math::integrate_singular

```cpp
expected<integral, error> integrate_singular(const function<double(double)>& f, double a, double b,
                                             const quad_options& o = {});
```

The integral of f over a finite [a, b] by the tanh–sinh rule (Takahasi and Mori), for an integrand singular at one
end or both — ln x, x^(−0.9), 1/√(1 − x²) — where it converges in a few hundred calls. The integrand is never called
at an end itself. b below a gives the negated integral; an infinite bound is an error ([integrate](integrate.md)
takes those). The header is `sgcl/math/integrate.h`.

## How it works

The substitution x = (a + b)/2 + (b − a)/2 · tanh(π/2 · sinh t) turns the integral into one over the whole line whose
integrand falls at a double exponential rate, summed by the trapezoidal rule. The distance of each node to its end
is computed directly, so the nodes come to within 1e-300 of a singular end without cancellation. Each level halves
the step, adding only the new nodes (so each doubles the calls); from the third level on, the run ends when two
levels agree to the tolerance, that difference the error's estimate; at most 12 levels. No allocation.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the integrand, finite inside the interval |
| `a`, `b` | the finite bounds |
| `o` | the tolerances ([quad_options](quad_options.md)); `max_intervals` is not used |

## Return value

The [integral](integral.md), or a [math::error](error/README.md), its code and its message:

- `not_finite`, `"integrate_singular: a NaN bound"`;
- `infinite_bound`, `"integrate_singular: finite bounds wanted (integrate takes infinite ones)"`;
- `not_finite`, `"integrate_singular: the function gave NaN or infinity"`;
- `no_convergence`, `"integrate_singular: 12 levels without the tolerance"`.

## Complexity

O(2^levels) calls of f: tens at the first level, doubling with each.

## Exceptions

What `f` throws, passed on.

## Notes

The integrand is given x, not its distance to the end: near an end at 0 the nodes are as fine as the doubles there
(down to 1e-300), but near an end b away from 0 a node is rounded to the spacing of the doubles at b, about ε·|b|, and
the nodes closer than that are left out. A singularity at such an end is resolved only as far as that spacing allows
(1/√(1 − x) to about eight digits); integrating f(b − u) over u from 0 to b − a moves it to 0.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    auto ln = math::integrate_singular([](double x) { return std::log(x); }, 0, 1);
    println("{:.12f} {}", ln->value, ln->evaluations);
    auto f = [](double x) { return std::pow(x, -0.9); };
    auto ts = math::integrate_singular(f, 0, 1);
    auto gk = math::integrate(f, 0, 1);
    println("{:.12f} {}, {:.12f} {}", ts->value, ts->evaluations, gk->value, gk->evaluations);
}
```

Output:

```text
-1.000000000000 58
10.000000000000 74, 10.000000000000 315
```

## See also

- [integrate](integrate.md)
- [README: math](README.md)
