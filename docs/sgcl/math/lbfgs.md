[sgcl](../README.md) › [math](README.md)

# sgcl::math::lbfgs

```cpp
using objective = function<double(span<const double> x)>;
using gradient = function<void(span<const double> x, span<double> g)>;

expected<optimum, error> lbfgs(const objective& f, const gradient& g,
                               span<const double> x0, const optimize_options& o = {});
```

A local minimum of a smooth function of many variables with its gradient, by the limited-memory BFGS method
(Nocedal 1980): a quasi-Newton direction from the last 10 steps and the changes of the gradient over them, so it
needs O(n) memory where BFGS needs n². scipy's `minimize(method='L-BFGS-B')` without bounds, gonum's
`optimize.LBFGS`. For thousands of variables, as for two. The header is `sgcl/math/optimize.h`.

## How it works

Each iteration forms the direction by the two-loop recursion over the stored pairs (the first is steepest descent, its
first trial a step of unit length), then a line search finds a step meeting the strong Wolfe conditions (a decrease of
1e-4 of the slope's prediction, the slope flattened to 0.9 of its start): the step triples until a minimizer is
bracketed, then the interval narrows by the cubic of the two ends' values and slopes, kept within its middle 80 %, at
most 20 evaluations. A pair is stored when its curvature is positive; a direction that is not one of descent drops the
history. It has converged when ‖g‖∞ ≤ tolerance · max(1, |f(x0)|). A run with no progress left at the doubles'
precision, or whose line search fails from steepest descent, ends with its best point. Memory: 2 · 10 vectors of n
doubles for the pairs and a few more of n; O(n) work an iteration beside the calls of f and g.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the objective |
| `g` | its gradient, written into the span given (n values) |
| `x0` | the start |
| `o` | the tolerance on the gradient, the bounds ([optimize_options](optimize_options.md)); `max_evaluations` 0 is max(200, 200n) |

## Return value

The [optimum](optimum.md), its `evaluations` the calls of f and g together; or a [math::error](error/README.md) of
the code `not_finite`, its message `"lbfgs: the function or the gradient gave NaN"`.

## Complexity

At most `max_evaluations` calls of f and g, and O(n) work beside each.

## Exceptions

What `f` or `g` throws, passed on; nothing is left behind.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // the Rosenbrock function of 20 variables, its minimum at (1, …, 1)
    auto f = [](span<const double> x) {
        double s = 0;
        for (size_t i : range(x.size() - 1)) {
            double t = x[i + 1] - x[i] * x[i];
            s += 100 * t * t + (1 - x[i]) * (1 - x[i]);
        }
        return s;
    };
    auto g = [](span<const double> x, span<double> grad) {
        for (size_t i : range(x.size())) {
            grad[i] = 0;
        }
        for (size_t i : range(x.size() - 1)) {
            double t = x[i + 1] - x[i] * x[i];
            grad[i] += -400 * x[i] * t - 2 * (1 - x[i]);
            grad[i + 1] += 200 * t;
        }
    };
    vector<double> x0(20, -1.0);
    auto r = math::lbfgs(f, g, x0);
    println("{} {:.6f} {:.6f} {:.2e}", r->converged, r->x[0], r->x[19], r->value);
}
```

Output:

```text
true 1.000000 1.000002 8.42e-12
```

## See also

- [nelder_mead](nelder_mead.md): without a gradient
- [levenberg_marquardt](levenberg_marquardt.md): a sum of squares
- [README: math](README.md)
