[sgcl](../README.md) › [math](README.md)

# sgcl::math::quad_options

```cpp
#include <sgcl/math/integrate.h>   // or <sgcl/math.h>

namespace sgcl::math {
    struct quad_options {
        double abs_tolerance = 1e-10;
        double rel_tolerance = 1e-10;
        uint32_t max_intervals = 1000;
    };
}
```

`sgcl::math::quad_options` is how [integrate](integrate.md) and [integrate_singular](integrate_singular.md) stop: when
the estimated error is at most max(`abs_tolerance`, `rel_tolerance`·|value|), or at a bound, which is an error.

## Member objects

| Member | Description |
|---|---|
| `abs_tolerance` | the absolute error asked; 1e-10 by default |
| `rel_tolerance` | the relative error asked; 1e-10 by default |
| `max_intervals` | [integrate](integrate.md)'s bound on the pieces of the interval, 40 bytes each; 1000 by default (not used by `integrate_singular`, bounded by its 12 levels) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    auto f = [](double x) { return std::sin(1 / x); };  // wild near 0
    auto loose = math::integrate(f, 1e-3, 1, {.abs_tolerance = 1e-6, .rel_tolerance = 0});
    println("{:.6f} {}", loose->value, loose->evaluations);
    println("{}", math::integrate(f, 1e-3, 1, {.max_intervals = 5}).error().message());
}
```

Output:

```text
0.504066 2919
integrate: max_intervals reached before the tolerance
```

## See also

- [integral](integral.md)
- [README: math](README.md)
