[sgcl](../../README.md) › [math](../README.md) › [family](README.md)

# sgcl::math::family::factorization

```cpp
#include <sgcl/math/family.h>   // or <sgcl/math.h>

namespace sgcl::math::family {
    struct factorization;  // solve(span<const double> b) const
                           //     -> expected<vector<double>, math::error>
}
```

The family of the factorizations of a matrix A, made once by the constructor: whatever gives the x of A x = b for a
right-hand side `b`, in the least-squares sense where A is not square, or says why its factors cannot, and declares
the family in one line. Its members are [lu](../lu/README.md), [cholesky](../cholesky/README.md),
[qr](../qr/README.md) and [svd](../svd/README.md). It is what scipy's `lu_factor`, `cho_factor` and the solvers over
them share, asked for statically. The family is static: a function over it takes the full class and calls its
operations through its own type.

## Contract

What a function over `const req::declares<math::family::factorization> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `solve(b)` | `solve(span<const double>) const`, exactly `expected<vector<double>, math::error>` | x of A x = b, of the least squares where A is not square; a [math::error](../error/README.md) where the factors cannot solve (`singular` of `lu`, `not_positive_definite` of `cholesky`, `rank_deficient` of `qr` without pivoting, `no_convergence` of `svd`); a `b` not of the rows of A is `invalid_argument` | required | the member's: 2n² for `lu` and `cholesky`, about 4mn for `qr`, O(mr + nr) for `svd`, r the rank |

The contract asks for no `noexcept`; `solve` allocates its result and throws for a `b` of the wrong length, and is
`noexcept` in no member.

The forms that solve many right-hand sides at once, a matrix B, the determinant, the inverse, the rank and the
factors are each class's own and outside the contract; so is the tolerance of `svd`'s `solve`, a second argument
with a default.

## Implications

`factorization` implies nothing and is implied by nothing.

## Provider

None. Each member solves in the library with its own factors.

## Value

None. Nothing in the library keeps a factorization whose kind it does not know.

## The form of a function

- A function over any factorization takes the full class,
  `const req::declares<math::family::factorization> auto& f`, and calls `f.solve(b)`: the class's own runs, a static
  call, and nothing is made at the call but the result. A task takes it by value, a copy of the handle, which shares
  the factors.
- A test checks membership with `static_assert(req::declares<T, math::family::factorization>)`, and its negation for
  a type outside the family: [matrix](../matrix/README.md), [eigen](../eigen/README.md), a class of the program with
  `solve` and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<math::family::factorization>;`, and `solve` of the
contract's shape; every function of the form above takes it then. Where its factors cannot solve, it answers as the
library's members do, with a [math::error](../error/README.md) it makes from a code,
`unexpected(math::error(math::errc::singular))`: the code's own sentence, compared by `code()` with the library's
errors of the same kind.

## Satisfied by

- [lu](../lu/README.md), [cholesky](../cholesky/README.md), [qr](../qr/README.md), [svd](../svd/README.md);
- a class derived from one of them, which finds its line;
- a class with the line and `solve`.

Not by [matrix](../matrix/README.md), what is factored; nor by [eigen](../eigen/README.md) and
[eigen_symmetric](../eigen_symmetric/README.md), the [eigenproblems](eigen_decomposition.md); nor by a class with
`solve` and no line.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

// A factorization of the program's own: a diagonal matrix, solved by division
class diagonal {
public:
    using families = sgcl::families<math::family::factorization>;

    explicit diagonal(const vector<double>& d)
    : _d(d) {
    }

    expected<vector<double>, math::error> solve(span<const double> b) const {
        if (b.size() != _d.size()) {
            throw invalid_argument("diagonal::solve: b of another length");
        }
        vector<double> x;
        for (int i : range(int(b.size()))) {
            if (_d[i] == 0) {
                return unexpected(math::error(math::errc::singular));
            }
            x.push_back(b[i] / _d[i]);
        }
        return x;
    }

private:
    vector<double> _d;
};

// Any factorization: the solutions of several right-hand sides, the factoring paid once
void solve_all(const req::declares<math::family::factorization> auto& f,
               const vector<vector<double>>& rhs) {
    for (const auto& b : rhs) {
        if (auto x = f.solve(b)) {
            println("{:.6f} {:.6f}", (*x)[0], (*x)[1]);
        } else {
            println("{} {}", x.error().message(), x.error().code() == math::errc::singular);
        }
    }
}

int main() {
    math::matrix a = {{4, 2}, {2, 3}};
    vector<vector<double>> rhs = {{6, 5}, {10, 11}};
    solve_all(math::cholesky(a), rhs);
    solve_all(math::qr(a), rhs);
    solve_all(diagonal({2, 4}), rhs);
    solve_all(diagonal({2, 0}), rhs);
    solve_all(math::lu(math::matrix{{1, 2}, {2, 4}}), rhs);
    println("{} {}", req::declares<diagonal, math::family::factorization>,
            req::declares<math::matrix, math::family::factorization>);
}
```

Output:

```text
1.000000 1.000000
1.000000 3.000000
1.000000 1.000000
1.000000 3.000000
3.000000 1.250000
5.000000 2.750000
math: the matrix is singular true
math: the matrix is singular true
lu::solve: the matrix is singular true
lu::solve: the matrix is singular true
true false
```

## See also

- [The families of math](README.md)
- [lu](../lu/README.md), [cholesky](../cholesky/README.md), [qr](../qr/README.md), [svd](../svd/README.md): the
  members
- [solve](../solve.md), [least_squares](../least_squares.md): the one-line forms
- [req::declares](../../core/req/declares.md)
