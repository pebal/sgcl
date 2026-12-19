[sgcl](../README.md) › [math](README.md)

# sgcl::math::solve_options

```cpp
#include <sgcl/math/optimize.h>   // or <sgcl/math.h>

namespace sgcl::math {
    struct solve_options {
        double tolerance = 1e-12;
        uint32_t max_iterations = 200;
    };
}
```

`sgcl::math::solve_options` is how [find_root](find_root.md), [newton](newton.md) and [minimize](minimize.md) — the
solvers of one variable — stop: at a tolerance on x, or at a bound on the iterations, each iteration one evaluation
of the function.

## Member objects

| Member | Description |
|---|---|
| `tolerance` | absolute, on x; a relative part of a few ε·\|x\| is added by each solver, so 0 asks for the precision of the doubles; 1e-12 by default |
| `max_iterations` | the iterations, past which the solver answers with an error; 200 by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    auto f = [](double x) { return std::exp(x) - 2; };
    auto coarse = math::find_root(f, 0, 1, {.tolerance = 1e-3});
    auto fine = math::find_root(f, 0, 1, {.tolerance = 0});
    println("{:.6f} {:.17g}", *coarse, *fine);
    println("{}", math::find_root(f, 0, 1, {.max_iterations = 1}).error().message());
}
```

Output:

```text
0.692921 0.69314718055994529
find_root: no convergence within max_iterations
```

## See also

- [find_root](find_root.md), [newton](newton.md), [minimize](minimize.md)
- [README: math](README.md)
