[sgcl](../README.md) › [math](README.md)

# sgcl::math::solve_ode

```cpp
using ode_function = function<void(double t, span<const double> y, span<double> dy)>;

expected<matrix, error> solve_ode(const ode_function& f, span<const double> y0,
                                  span<const double> times, const ode_options& o = {});
```

The solution of the system of ordinary differential equations y′ = f(t, y), y(times[0]) = y0, at each of the
times: scipy's `solve_ivp(method='RK45', t_eval=times)`, MATLAB's `ode45`. `f` writes the derivative dy of y's size.
The times go up or down (repeated ones allowed), the first the start; row i of the result is the state at times[i],
one column a component. For non-stiff problems; a stiff one shows as tiny steps and an error. The header is
`sgcl/math/integrate.h`.

## How it works

The explicit Runge–Kutta pair of Dormand and Prince of orders 5 and 4: six new calls of f a step (the last call of a
step is the first of the next), the step accepted when the RMS over the components of errᵢ / (atol + rtol ·
max(|yᵢ|, |y_newᵢ|)) is at most 1, the next step 0.9 · err^(−1/5) times this one, clamped to [0.2, 10] (no growth
right after a rejection); the first step by Hairer's estimate unless given. The steps are not cut to land on the
times: the state at a time inside a step comes from the pair's continuous extension of order 4 (the cubic Hermite
interpolant of the step plus Dormand and Prince's correction). Memory: the result (times × components doubles,
checked before allocating) and eleven vectors of the components.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the right-hand side: given t and y, writes dy |
| `y0` | the state at times[0] |
| `times` | the times of the output, ascending or descending, times[0] the start |
| `o` | the tolerances and the bounds on the steps ([ode_options](ode_options.md)) |

## Return value

The times × components [matrix](matrix/README.md) (0 rows for no times), or a [math::error](error/README.md), its
code and its message:

- `not_finite`, `"solve_ode: the function gave NaN or infinity"`;
- `limit_reached`, `"solve_ode: max_steps reached"`;
- `no_convergence`, `"solve_ode: the step fell below the precision of t (stiff or singular)"`.

## Complexity

Six calls of f a step; the steps as the tolerance and the problem need them, at most `max_steps`.

## Exceptions

- `invalid_argument` for a NaN time, an infinite first or last time, or times neither ascending nor descending.
- `length_error` when times × components × 8 bytes does not fit in `size_t`.
- What `f` throws, passed on; nothing is left behind.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    // a pendulum, θ'' = -sin θ, from θ = 1 at rest
    auto pendulum = [](double, span<const double> y, span<double> dy) {
        dy[0] = y[1];
        dy[1] = -std::sin(y[0]);
    };
    vector<double> y0 = {1, 0};
    vector<double> times;
    for (int i : range(5)) {
        times.push_back(i);
    }
    math::ode_options tight = {.rel_tolerance = 1e-10, .abs_tolerance = 1e-12};
    auto path = math::solve_ode(pendulum, y0, times, tight);
    for (int i : range(5)) {
        println("{} {:+.8f} {:+.8f}", times[i], (*path)(i, 0), (*path)(i, 1));
    }
}
```

Output:

```text
0 +1.00000000 +0.00000000
1 +0.60008537 -0.75496371
2 -0.30620096 -0.90904710
3 -0.94875160 -0.29118997
4 -0.82576757 +0.52476784
```

## See also

- [ode_options](ode_options.md)
- [integrate](integrate.md)
- [README: math](README.md)
