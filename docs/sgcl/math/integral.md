[sgcl](../README.md) › [math](README.md)

# sgcl::math::integral

```cpp
#include <sgcl/math/integrate.h>   // or <sgcl/math.h>

namespace sgcl::math {
    struct integral {
        double value = 0;
        double error = 0;
        uint32_t evaluations = 0;
    };
}
```

`sgcl::math::integral` is what [integrate](integrate.md) and [integrate_singular](integrate_singular.md) find: the
value of the integral, an estimate of its error, and the calls of the integrand it took — scipy's `quad` answers the
first two.

## Member objects

| Member | Description |
|---|---|
| `value` | the integral's estimate |
| `error` | the estimate of \|value − the integral\|, at most the tolerance asked when the answer is not an error |
| `evaluations` | the calls of the integrand |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    math::integral r = *math::integrate([](double x) { return std::exp(-x * x); }, 0, 3);
    println("{:.15f} {:.1e} {}", r.value, r.error, r.evaluations);
}
```

Output:

```text
0.886207348259521 3.2e-11 21
```

## See also

- [integrate](integrate.md), [integrate_singular](integrate_singular.md)
- [README: math](README.md)
