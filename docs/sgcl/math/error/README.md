[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::error

```cpp
#include <sgcl/math/error.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class error {
    public:
        using families = sgcl::families<sgcl::family::error>;
    };
}
```

`sgcl::math::error` is what the numbers decided when a computation of the module gave no result: a matrix that is
singular or not positive definite, an iteration that did not converge, a function that gave NaN, a bound of the
options reached. It is the one error of the factorizations and solvers of linear algebra
([lu](../lu/README.md), [cholesky](../cholesky/README.md), [qr](../qr/README.md), [svd](../svd/README.md) and the
one-line [solve](../solve.md), [least_squares](../least_squares.md), [inverse](../inverse.md), [rank](../rank.md)),
of the quadratures and the ODEs ([integrate](../integrate.md), [integrate_singular](../integrate_singular.md),
[solve_ode](../solve_ode.md)) and of the roots and minima ([find_root](../find_root.md), [newton](../newton.md),
[minimize](../minimize.md), [nelder_mead](../nelder_mead.md), [lbfgs](../lbfgs.md),
[levenberg_marquardt](../levenberg_marquardt.md)): a [code](code.md) a program branches on, and a sentence for
people that names the function, `"lu::solve: the matrix is singular"`. scipy raises `LinAlgError` with the same kind
of sentence and gonum returns an `error` value; here it comes back in an [expected](../../core/expected/README.md).

Text that is not a number is not this error but a [parse_error](../parse_error/README.md), a graph's cycle a
[cycle_error](../cycle_error/README.md); a mistake of the program — shapes that do not fit together, a wrong
argument — throws (`invalid_argument`) instead.

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of
  them, `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).
- A value of 16 bytes: the code and a pointer to a sentence that lives as long as the program. It is copied,
  compared and held in an `expected` anywhere, with nothing to allocate until [message](message.md) makes a
  `string` of the sentence.
- The library's errors carry a sentence naming their function. A program makes one of a code alone
  ([constructor](error.md)), with the code's own sentence (`"math: the matrix is singular"`): what a factorization
  of its own, a member of [family::factorization](../family/factorization.md), answers. Such an error is not equal
  to the library's of the same code, whose sentence differs: where only the kind matters, compare [code](code.md).
- A program that read the error as a text before writes `.error().message()`, or better tests `.error().code()`.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](error.md) | an error of a code, with the code's own sentence |

#### Observers

| Function | Description |
|---|---|
| [code](code.md) | why, an [errc](../errc.md) |
| [message](message.md) | the sentence, its function's name first |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | the same code and the same sentence |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2}, {2, 4}};
    auto x = math::solve(a, vector<double>{1, 2});
    if (!x) {
        const math::error& e = x.error();
        println("{}", e.message());
        println("{}", e.code() == math::errc::singular);
        println("{} {}", e == math::error(math::errc::singular),
                e.code() == math::error(math::errc::singular).code());
    }
}
```

Output:

```text
lu::solve: the matrix is singular
true
false true
```

## See also

- [errc](../errc.md): the codes
- [parse_error](../parse_error/README.md), [cycle_error](../cycle_error/README.md): the module's other errors
- [family::factorization](../family/factorization.md): a program's member fails with this error
- [sgcl::math](../README.md)
- [family::error](../../core/family/error.md): the family of the library's errors, taken by
  `const req::declares<family::error> auto&`
