[sgcl](../README.md) › [math](README.md)

# sgcl::math::uniform

```cpp
#include <sgcl/math/distributions.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class uniform {
    public:
        using families = sgcl::families<family::distribution>;
    };
}
```

`sgcl::math::uniform` is the continuous uniform distribution on [lower, upper]: every value of the interval equally
likely. scipy's `stats.uniform(loc, scale)`, gonum's `distuv.Uniform`; the default is [0, 1].

## Rules

- **A value of its parameters**, checked once in the constructor: a parameter outside its domain, NaN or infinite is
  `invalid_argument`. A copy is a copy, and it lives anywhere. The functions never throw and allocate nothing.
- **Each tail on its own.** `sf(x)` = 1 − `cdf(x)` is computed directly, so a tail far out keeps its relative
  precision, and `isf(q)` is the inverse of `sf`: `quantile(1e-300)` and `isf(1e-300)` are both to full precision.
- **Outside the support** the density is 0 (`log_pdf` −infinity) and `cdf` is 0 or 1. A probability outside [0, 1] or
  NaN given to `quantile` or `isf` gives NaN.
- **Accuracy** (against mpmath at 50 digits; tests `Distributions.*`): `cdf` and `sf` within 1e-13 + 4ε·|ln F| + 4ε·κ
  relative, κ = |x| f(x) / F the condition of F at x; the density within 1e-13 + 4ε·|x (ln f)′(x)|; `quantile` and
  `isf` within 1e-12 relative over the tested parameters.

## How it works

The functions are the straight lines they are: the density 1/(upper − lower) inside, `cdf` (x − lower)/(upper −
lower), `sf` (upper − x)/(upper − lower) on its own, `quantile` lower + p·(upper − lower) and `isf` upper − q·(upper −
lower). `sample` is lower + `next_double()`·(upper − lower), `next_double` of the [random](random/README.md) given.

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | `explicit uniform(double lower = 0, double upper = 1)`: finite bounds, lower below upper |
| `lower`, `upper` | `double lower() const noexcept`, `double upper() const noexcept`: the bounds |
| `mean` | `double mean() const noexcept`: (lower + upper)/2 |
| `variance` | `double variance() const noexcept`: (upper − lower)²/12 |
| `pdf`, `log_pdf` | `double pdf(double x) const noexcept`: 1/(upper − lower) on [lower, upper], 0 outside; `log_pdf` its logarithm, computed directly |
| `cdf` | `double cdf(double x) const noexcept`: (x − lower)/(upper − lower), clamped to [0, 1] |
| `sf` | `double sf(double x) const noexcept`: (upper − x)/(upper − lower), clamped |
| `quantile` | `double quantile(double p) const noexcept`: lower + p·(upper − lower) |
| `isf` | `double isf(double q) const noexcept`: upper − q·(upper − lower) |
| `sample` | `double sample(random& r) const noexcept`: a draw from `r` |

## Complexity

Every function in constant time.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::uniform u(2, 6);
    println("{} {} {}", u.mean(), u.variance(), u.pdf(3));
    println("{} {} {}", u.cdf(3), u.sf(3), u.quantile(0.25));
}
```

Output:

```text
4 1.3333333333333333 0.25
0.25 0.75 3
```

## See also

- [random](random/README.md): `next_double`
- [family::distribution](family/distribution.md): the family of the distributions, and a function over any of them
- [README: math](README.md)
