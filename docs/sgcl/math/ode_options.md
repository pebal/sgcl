[sgcl](../README.md) › [math](README.md)

# sgcl::math::ode_options

```cpp
#include <sgcl/math/integrate.h>   // or <sgcl/math.h>

namespace sgcl::math {
    struct ode_options {
        double rel_tolerance = 1e-6;
        double abs_tolerance = 1e-9;
        double first_step = 0;
        double max_step = 0;
        uint64_t max_steps = 100000;
    };
}
```

`sgcl::math::ode_options` is how [solve_ode](solve_ode.md) controls its steps: the local error of each step is kept
within the tolerances, component by component, scipy's `rtol` and `atol`.

## Member objects

| Member | Description |
|---|---|
| `rel_tolerance` | the relative tolerance of a component; 1e-6 by default |
| `abs_tolerance` | the absolute tolerance, for components near 0; 1e-9 by default |
| `first_step` | the first step's length; 0 by default: chosen from the problem (Hairer's estimate) |
| `max_step` | the longest step; 0 by default: the span of the times |
| `max_steps` | the steps tried, past which the run is an error; 100000 by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // y' = -y, y(0) = 1: y(1) = 1/e
    auto f = [](double, span<const double> y, span<double> dy) { dy[0] = -y[0]; };
    vector<double> y0 = {1};
    vector<double> times = {0, 1};
    auto loose = math::solve_ode(f, y0, times);
    auto tight = math::solve_ode(f, y0, times, {.rel_tolerance = 1e-12, .abs_tolerance = 1e-14});
    println("{:.12f} {:.12f}", (*loose)(1, 0), (*tight)(1, 0));
}
```

Output:

```text
0.367879536150 0.367879441172
```

## See also

- [solve_ode](solve_ode.md)
- [README: math](README.md)
