[sgcl](../README.md) › [math](README.md)

# sgcl::math::optimize_options

```cpp
#include <sgcl/math/optimize.h>   // or <sgcl/math.h>

namespace sgcl::math {
    struct optimize_options {
        double tolerance = 1e-8;
        uint32_t max_iterations = 1000;
        uint32_t max_evaluations = 0;
    };
}
```

`sgcl::math::optimize_options` is how the minimizers of many variables — [nelder_mead](nelder_mead.md),
[lbfgs](lbfgs.md) and [levenberg_marquardt](levenberg_marquardt.md) — stop. Each run ends at its convergence test, at
`max_iterations` or at `max_evaluations`, whichever comes first; a run ended by a bound returns its best point with
`converged` false.

## Member objects

| Member | Description |
|---|---|
| `tolerance` | the convergence test's threshold, as each method defines it; 1e-8 by default |
| `max_iterations` | the iterations; 1000 by default |
| `max_evaluations` | the calls of the function; 0 by default: 200 a variable and at least 200 (Nelder–Mead, L-BFGS), 200·(n + 1) residual calls with a Jacobian and 200·(n + 1)² without one (Levenberg–Marquardt) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    auto rosenbrock = [](span<const double> x) {
        return 100 * (x[1] - x[0] * x[0]) * (x[1] - x[0] * x[0]) + (1 - x[0]) * (1 - x[0]);
    };
    vector<double> x0 = {-1.2, 1};
    auto short_run = math::nelder_mead(rosenbrock, x0, {.max_evaluations = 50});
    auto full_run = math::nelder_mead(rosenbrock, x0, {.tolerance = 1e-10});
    println("{} {}", short_run->converged, short_run->evaluations);
    println("{} {:.6f} {:.6f}", full_run->converged, full_run->x[0], full_run->x[1]);
}
```

Output:

```text
false 50
true 1.000000 1.000000
```

## See also

- [optimum](optimum.md)
- [README: math](README.md)
