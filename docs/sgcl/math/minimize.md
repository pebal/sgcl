[sgcl](../README.md) › [math](README.md)

# sgcl::math::minimize

```cpp
expected<minimum, error> minimize(const function<double(double)>& f, double a, double b,
                                  const solve_options& o = {});
```

A local minimum of f in [a, b] (the bounds in either order) without derivatives: golden section search with
parabolic steps, scipy's `minimize_scalar(method='bounded')`. For a function with one minimum in the interval it is
that minimum; otherwise one of the local ones. The position is within 2(√ε|x| + tolerance/2): a minimum's position is
known only to about √ε of its value's precision, as f is flat there. The header is `sgcl/math/optimize.h`.

## How it works

f is called once at the golden section point of [a, b] and once an iteration. The interval and the three lowest
samples are kept; the next point is the vertex of the parabola through those three, taken when it lies inside the
interval and moves no farther than the step before the last; otherwise, and whenever three evaluations in a row have
left the interval above half the length it had at its last halving, a golden section step from the best point into
the longer of its two sides. A step shorter than the tolerance becomes a step of the tolerance, which closes that
side. The run ends when the best point is within twice the tolerance of both ends. The work is bounded by
`o.max_iterations`: at most `max_iterations` + 1 calls of f, then an error. On the test set of the library's tests
(10 intervals) it takes 166 calls in all, as scipy's bounded method does. No allocation.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the function |
| `a`, `b` | the interval |
| `o` | the tolerance on x and the bound on the iterations ([solve_options](solve_options.md)) |

## Return value

The [minimum](minimum.md), or a [math::error](error/README.md), its code and its message:

- `not_finite`, `"minimize: a NaN bound"`;
- `not_finite`, `"minimize: the function gave NaN"`;
- `limit_reached`, `"minimize: no convergence within max_iterations"`.

## Complexity

At most `o.max_iterations` + 1 calls of f.

## Exceptions

What `f` throws, passed on.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    auto m = math::minimize([](double x) { return x * x - std::sin(5 * x); }, -1, 1);
    println("{:.8f} {:.8f} {}", m->x, m->value, m->iterations);
}
```

Output:

```text
0.29083931 -0.90862244 10
```

## See also

- [minimum](minimum.md)
- [nelder_mead](nelder_mead.md), [lbfgs](lbfgs.md): many variables
- [README: math](README.md)
