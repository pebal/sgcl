[sgcl](../README.md) › [math](README.md)

# sgcl::math::errc

```cpp
#include <sgcl/math/error.h>   // or <sgcl/math.h>

namespace sgcl::math {
    enum class errc : uint8_t {
        singular = 1,
        not_positive_definite,
        rank_deficient,
        no_convergence,
        not_finite,
        no_sign_change,
        limit_reached,
        zero_derivative,
        infinite_bound
    };
}
```

Why a computation of the module gave no result: one list for linear algebra, the quadratures, the ODEs and the
solvers, each function using the codes that mean something for it. The code of an [error](error/README.md) is one
of these ([code](error/code.md)). The values start at 1; new codes go at the end, the values of these never change.

| Value | Description |
|---|---|
| `singular` | a pivot of [lu](lu/README.md) exactly zero: [lu::solve](lu/solve.md), [lu::inverse](lu/inverse.md), [solve](solve.md), [inverse](inverse.md) |
| `not_positive_definite` | a pivot of [cholesky](cholesky/README.md) not above zero: [cholesky::solve](cholesky/solve.md) |
| `rank_deficient` | a zero on the diagonal of R of a [qr](qr/README.md) without pivoting: [qr::solve](qr/solve.md) |
| `no_convergence` | the iteration of an [svd](svd/README.md) on finite values ([svd::solve](svd/solve.md), [svd::pinv](svd/pinv.md), [least_squares](least_squares.md), [rank](rank.md)); an interval too small to bisect ([integrate](integrate.md)); 12 levels of [integrate_singular](integrate_singular.md); a step below the precision of t ([solve_ode](solve_ode.md)) |
| `not_finite` | the function, its derivative, the gradient, the residuals or the Jacobian gave NaN (or infinity where the method cannot go on), a bound is NaN, a matrix holds one ([rank](rank.md), [svd::solve](svd/solve.md), [svd::pinv](svd/pinv.md), [least_squares](least_squares.md)) |
| `no_sign_change` | f(a) and f(b) of the same sign: [find_root](find_root.md) |
| `limit_reached` | `max_iterations`, `max_intervals` or `max_steps` reached before the tolerance: [find_root](find_root.md), [newton](newton.md), [minimize](minimize.md), [integrate](integrate.md), [solve_ode](solve_ode.md) |
| `zero_derivative` | a zero derivative with no bracket to fall back on: [newton](newton.md) |
| `infinite_bound` | an infinite bound given to [integrate_singular](integrate_singular.md), which [integrate](integrate.md) takes |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    auto r = math::integrate_singular([](double x) { return x; }, 0, INFINITY);
    println("{}", r.error().code() == math::errc::infinite_bound);
    println("{}", int(math::errc::singular));
}
```

Output:

```text
true
1
```

## See also

- [error](error/README.md): the code with its sentence
- [sgcl::math](README.md)
