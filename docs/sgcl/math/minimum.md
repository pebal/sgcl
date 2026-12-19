[sgcl](../README.md) › [math](README.md)

# sgcl::math::minimum

```cpp
#include <sgcl/math/optimize.h>   // or <sgcl/math.h>

namespace sgcl::math {
    struct minimum {
        double x = 0;
        double value = 0;
        uint32_t iterations = 0;
    };
}
```

`sgcl::math::minimum` is what [minimize](minimize.md) finds: the position of a minimum of a function of one variable,
the value there, and the iterations it took.

## Member objects

| Member | Description |
|---|---|
| `x` | the position, within the tolerance [minimize](minimize.md) states |
| `value` | f(x) |
| `iterations` | the iterations, one call of f each; the calls are one more |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::minimum m = *math::minimize([](double x) { return (x - 2) * (x - 2) + 1; }, 0, 5);
    println("{:.8f} {:.8f} {}", m.x, m.value, m.iterations);
}
```

Output:

```text
2.00000000 1.00000000 5
```

## See also

- [minimize](minimize.md)
- [README: math](README.md)
