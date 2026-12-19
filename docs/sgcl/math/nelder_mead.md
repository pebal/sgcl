[sgcl](../README.md) › [math](README.md)

# sgcl::math::nelder_mead

```cpp
using objective = function<double(span<const double> x)>;

expected<optimum, error> nelder_mead(const objective& f, span<const double> x0,
                                     const optimize_options& o = {});
```

A local minimum of a function of many variables without derivatives, by the simplex method of Nelder and Mead
(1965), scipy's `minimize(method='Nelder-Mead')` and gonum's `optimize.NelderMead`: robust on noisy or non-smooth
functions, slow on many variables (it suits a few, up to about ten). The header is `sgcl/math/optimize.h`.

## How it works

The simplex starts at x0 and the n points with one coordinate of x0 moved by 5 % (by 0.00025 where it is 0). Each
iteration sorts the n + 1 points by their values and replaces the worst with its reflection through the centroid of
the others, an expansion (twice as far) or a contraction (half), or shrinks every point halfway toward the best: the
standard coefficients 1, 2, ½ and ½. It has converged when every point is within the tolerance of the best in each
coordinate and in its value. The points take (n + 1)·n doubles, and each iteration copies them once to put them in
order: O(n² + n log n) work an iteration beside 1 to n + 2 calls of f.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the objective, a function of a span of n doubles; a lambda converts |
| `x0` | the start, n values |
| `o` | the tolerance on x and on f, the bounds ([optimize_options](optimize_options.md)); `max_evaluations` 0 is max(200, 200n) |

## Return value

The [optimum](optimum.md), `converged` false when a bound ended the run; or a [math::error](error/README.md) of the
code `not_finite`, its message `"nelder_mead: the function gave NaN"`. An empty x0 converges at once.

## Complexity

At most `max_evaluations` calls of f, and O(n²) work beside each.

## Exceptions

What `f` throws, passed on; nothing is left behind.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    // |x - 1| + |y + 2|: no gradient at the minimum
    auto f = [](span<const double> x) { return std::fabs(x[0] - 1) + std::fabs(x[1] + 2); };
    vector<double> x0 = {0, 0};
    auto r = math::nelder_mead(f, x0, {.tolerance = 1e-10});
    println("{} {:.6f} {:.6f}", r->converged, r->x[0], r->x[1]);
}
```

Output:

```text
true 1.000000 -2.000000
```

## See also

- [lbfgs](lbfgs.md): a smooth function with its gradient
- [minimize](minimize.md): one variable
- [README: math](README.md)
