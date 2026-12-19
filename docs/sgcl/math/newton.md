[sgcl](../README.md) › [math](README.md)

# sgcl::math::newton

```cpp
expected<double, error> newton(const function<double(double)>& f,
                               const function<double(double)>& df, double x0,
                               const solve_options& o = {});
```

A root of f by Newton's iteration from x0 with its derivative df, x ← x − f(x)/f′(x): quadratic convergence near a
simple root, where [find_root](find_root.md) needs a bracket to begin with. Once two points of opposite signs have
been seen, a step that would leave their bracket is a bisection of it instead, so the iteration cannot run away from
a root it has bracketed. The header is `sgcl/math/optimize.h`.

## How it works

An iteration calls df at x and f at the new point. The run ends when a step is at most tolerance + 4ε|x|, when the
bracket seen is that narrow, or when f is exactly 0; at most `o.max_iterations` iterations. No allocation.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the function |
| `df` | its derivative |
| `x0` | the start |
| `o` | the tolerance and the bound on the iterations ([solve_options](solve_options.md)) |

## Return value

The root, or a [math::error](error/README.md), its code and its message:

- `not_finite`, `"newton: the function gave NaN"`, `"newton: the derivative gave NaN"`;
- `zero_derivative`, `"newton: a zero derivative outside a bracket"`: a zero or an infinite step before a sign change
  was seen;
- `limit_reached`, `"newton: no convergence within max_iterations"`.

## Complexity

At most `o.max_iterations` calls of each of f and df, and one more of f.

## Exceptions

What `f` or `df` throws, passed on.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // the cube root of 2
    auto cube = [](double x) { return x * x * x - 2; };
    auto slope = [](double x) { return 3 * x * x; };
    auto r = math::newton(cube, slope, 1);
    println("{:.15f}", *r);
    auto flat = math::newton([](double x) { return x * x + 1; }, [](double x) { return 2 * x; }, 0);
    println("{}", flat.error().message());
}
```

Output:

```text
1.259921049893928
newton: a zero derivative outside a bracket
```

## See also

- [find_root](find_root.md): without a derivative, from a bracket
- [README: math](README.md)
