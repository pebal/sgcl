[sgcl](../README.md) › [math](README.md)

# sgcl::math::find_root

```cpp
expected<double, error> find_root(const function<double(double)>& f, double a, double b,
                                  const solve_options& o = {});
```

A root of f in the bracket [a, b], f(a) and f(b) of opposite signs or one of them 0: what scipy's `brentq` is for;
Go's standard library and gonum have none. The bracket is kept at every step, so the root is always inside it, and
interpolation makes the convergence fast near a simple root. The answer is within tolerance + 2ε|x| of a root (or of a
sign change: a discontinuity is found as well). The header is `sgcl/math/optimize.h`.

## How it works

f is called at a and b, then once an iteration. Each new point replaces the end of the bracket that has its sign.
The next point is the zero of the inverse quadratic through the three latest evaluations (the secant line while
only two are distinct), taken when it lies on the half of the bracket next to the end of the smaller |f| and moves
at most ¾ as far as the last step; otherwise, and whenever three evaluations in a row have left the bracket above
half the width it had at its last halving, the point is the midpoint. A point within half the tolerance of the best
end becomes a step of that length toward the other end, which closes the bracket on the root. The run ends when the
bracket's width is at most tolerance + 2ε|x|, the best end returned. The work is bounded by `o.max_iterations`: at
most `max_iterations` + 2 calls of f, then an error. On the test set of the library's tests (14 brackets, roots from
mpmath) it takes 350 calls in all where scipy's `brentq` takes 405. No allocation.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the function; a lambda converts |
| `a`, `b` | the bracket, in either order |
| `o` | the tolerance and the bound on the iterations ([solve_options](solve_options.md)) |

## Return value

The root, or a [math::error](error/README.md), its code and its message:

- `no_sign_change`, `"find_root: f(a) and f(b) have the same sign"`;
- `not_finite`, `"find_root: the function gave NaN"`;
- `limit_reached`, `"find_root: no convergence within max_iterations"`.

## Complexity

At most `o.max_iterations` + 2 calls of f; near a simple root a few after the bracket is small.

## Exceptions

What `f` throws, passed on; nothing is left behind.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    int calls = 0;
    auto f = [&](double x) {
        ++calls;
        return std::cos(x) - x;
    };
    auto r = math::find_root(f, 0, 1);
    println("{:.15f} after {} calls", *r, calls);
    println("{}", math::find_root(f, 2, 3).error().message());
}
```

Output:

```text
0.739085133215161 after 8 calls
find_root: f(a) and f(b) have the same sign
```

## See also

- [newton](newton.md): from a start, with the derivative
- [minimize](minimize.md)
- [README: math](README.md)
