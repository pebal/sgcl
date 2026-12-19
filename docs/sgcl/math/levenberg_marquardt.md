[sgcl](../README.md) › [math](README.md)

# sgcl::math::levenberg_marquardt

```cpp
using residuals = function<void(span<const double> x, span<double> r)>;
using jacobian = function<void(span<const double> x, const mdslice<double, 2>& j)>;

expected<optimum, error> levenberg_marquardt(const residuals& r, size_t m, span<const double> x0,
                                             const optimize_options& o = {},
                                             const jacobian& j = {});
```

Nonlinear least squares: the x of n parameters minimizing ½ Σ rᵢ(x)² over m residuals, by the Levenberg–Marquardt
method with Moré's scaling (1978) — fitting a model to data, a curve to points, a camera to its images. scipy's
`least_squares(method='lm')` (MINPACK's `lmder` and `lmdif`) and `curve_fit`. The header is `sgcl/math/optimize.h`.

The residuals are written by `r` into the span of m values it is given, valid for that call. The Jacobian J (m × n,
J(i, k) = ∂rᵢ/∂x_k), when `j` is given, is written into the view; without it, forward differences of steps √ε·|x_k|
(√ε for a zero x_k) cost n residual calls each time J is needed.

## How it works

Each step is the least-squares solution of [J D⁻¹; √λ I] u = [−r; 0] by [qr](qr/README.md), δ = D⁻¹u, D the largest
column norms of J seen so far: in D's units the step does not depend on the units of the parameters, and a column of
small units is not taken for a dependent one. The damping λ follows Nielsen's update: down after a step that
reduces the cost as the linear model predicts, up (doubling its factor) after one that does not, and up for a trial
point whose residuals are NaN or infinite, a step rejected like any other. The run has converged when the largest
cosine between r and a column of J is at most the tolerance (|J_kᵀr| ≤ tolerance · ‖J_k‖ ‖r‖, free of the residuals'
units), or r = 0. The step test ‖Dδ‖ ≤ tolerance · (‖Dx‖ + tolerance · ‖D‖) and a relative decrease of the cost below
tolerance² stop the run only at a step near Gauss–Newton's (λ ≤ 1), and report it converged only where the cosine is
at most √tolerance or ‖r‖ fell to √ε of its start (a zero-residual problem); a run stopped elsewhere, or by the
bounds, reports `converged` false. Memory: J (m × n) and the augmented (m + n) × n system with its factorization, a
step; O((m + n) n²) work a step. On the 27 problems of NIST's nonlinear regression reference set, from both starts,
the certified values are reached to 4 digits or more in 52 of the 54 runs at the default options.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the residuals at x, written into a span of m values |
| `m` | the number of residuals, at least 1 |
| `x0` | the start, n parameters |
| `o` | the tolerance, the bounds ([optimize_options](optimize_options.md)); `max_evaluations` 0 is 200·(n + 1) residual calls with a Jacobian and 200·(n + 1)² without one |
| `j` | the Jacobian at x, written into an m × n view; empty by default: forward differences |

## Return value

The [optimum](optimum.md), its `value` ½ Σ r², its `evaluations` the residual calls (the differences included); or
a [math::error](error/README.md) of the code `not_finite`, its message:

- `"levenberg_marquardt: the residuals gave NaN"`, at the start;
- `"levenberg_marquardt: the Jacobian gave NaN"`.

## Complexity

At most `max_evaluations` residual calls, and O((m + n) n²) work a step.

## Exceptions

- `invalid_argument` when `m` is 0.
- What `r` or `j` throws, passed on; nothing is left behind.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    // y = a e^(-b t) through noisy points
    vector<double> t = {0, 1, 2, 3, 4, 5, 6, 7};
    vector<double> y = {5.02, 3.03, 1.85, 1.11, 0.68, 0.41, 0.25, 0.15};
    auto residuals = [&](span<const double> p, span<double> r) {
        for (size_t i : range(t.size())) {
            r[i] = p[0] * std::exp(-p[1] * t[i]) - y[i];
        }
    };
    vector<double> start = {1, 1};
    auto fit = math::levenberg_marquardt(residuals, t.size(), start);
    println("{} a = {:.4f} b = {:.4f}", fit->converged, fit->x[0], fit->x[1]);
    println("cost {:.3e} after {} calls", fit->value, fit->evaluations);
}
```

Output:

```text
true a = 5.0170 b = 0.5012
cost 1.124e-04 after 41 calls
```

## See also

- [least_squares](least_squares.md): a linear model
- [lbfgs](lbfgs.md): a general smooth function
- [README: math](README.md)
