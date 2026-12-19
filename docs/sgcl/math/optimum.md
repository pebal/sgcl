[sgcl](../README.md) › [math](README.md)

# sgcl::math::optimum

```cpp
#include <sgcl/math/optimize.h>   // or <sgcl/math.h>

namespace sgcl::math {
    struct optimum {
        vector<double> x;
        double value = 0;
        uint32_t iterations = 0;
        uint32_t evaluations = 0;
        bool converged = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::optimum` is what the minimizers of many variables find: the best point, the value there, the work done,
and whether the convergence test was met. A run ended by `max_iterations` or `max_evaluations` is not an error: its
best point comes back with `converged` false, and the program decides what it is worth.

## Member objects

| Member | Description |
|---|---|
| `x` | the best point found |
| `value` | f(x); for [levenberg_marquardt](levenberg_marquardt.md) ½ Σ rᵢ(x)², scipy's `cost` |
| `iterations` | the iterations of the method |
| `evaluations` | the calls of the function (with its gradient's counted once); for Levenberg–Marquardt the residual calls, the differences of a Jacobian among them |
| `converged` | the convergence test met; false when a bound ended the run |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    auto bowl = [](span<const double> x) {
        return (x[0] - 1) * (x[0] - 1) + 4 * x[1] * x[1];
    };
    vector<double> x0 = {5, 5};
    math::optimum best = *math::nelder_mead(bowl, x0);
    println("{} {:.6f} {:.6f} {:.2e}", best.converged, best.x[0], best.x[1], best.value);
    println("{} {}", best.iterations, best.evaluations);
}
```

Output:

```text
true 1.000000 -0.000000 1.63e-17
77 151
```

## See also

- [optimize_options](optimize_options.md)
- [nelder_mead](nelder_mead.md), [lbfgs](lbfgs.md), [levenberg_marquardt](levenberg_marquardt.md)
- [README: math](README.md)
