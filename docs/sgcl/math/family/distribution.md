[sgcl](../../README.md) › [math](../README.md) › [family](README.md)

# sgcl::math::family::distribution

```cpp
#include <sgcl/math/family.h>   // or <sgcl/math.h>

namespace sgcl::math::family {
    struct distribution;  // mean() -> double, variance() -> double, quantile(p), isf(q),
                          // sample(random&), each const
}
```

The family of the probability distributions: whatever has a mean and a variance, the inverse of its distribution
function and of its complement, and a draw from a [random](../random/README.md), and declares the family in one
line. Its members are the eleven of `sgcl/math/distributions.h`, the continuous [normal](../normal.md),
[lognormal](../lognormal.md), [uniform](../uniform.md), [exponential](../exponential.md),
[gamma_dist](../gamma_dist.md), [beta_dist](../beta_dist.md), [chi_squared](../chi_squared.md),
[student_t](../student_t.md) and [fisher_f](../fisher_f.md), and the discrete [binomial](../binomial.md) and
[poisson](../poisson.md). It is what scipy's `rv_continuous` and `rv_discrete` share, asked for statically. The
family is static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<math::family::distribution> auto&` may call; each member is `const`.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `mean()` | `mean() const`, exactly `double` | the mean; NaN where it does not exist (student_t of df ≤ 1) | required | constant |
| `variance()` | `variance() const`, exactly `double` | the variance; infinite or NaN where the member's page says | required | constant |
| `quantile(p)` | `quantile(double) const`, a `double`, or the `uint64_t` of a discrete one | the inverse of the distribution function: the x with `cdf(x)` = p; of a discrete one the least k with `cdf(k)` ≥ p | required | constant; a discrete one's a bisection, O(log n) evaluations of `cdf` for the binomial and O(log λ) for the Poisson |
| `isf(q)` | `isf(double) const`, of the type of `quantile` | the inverse of the complement: the x with `sf(x)` = q; of a discrete one the least k with `sf(k)` ≤ q | required | as `quantile` |
| `sample(r)` | `sample(random&) const`, of the type of `quantile` | a draw from `r` | required | constant; a few draws of `r` on average for the gamma and the beta |

The contract asks for no `noexcept`; every member of the library declares the five `noexcept` but the `sample` of a
discrete one.

`cdf(x)` and `sf(x)` are each member's, outside the contract: their argument is the kind's, a `double` for a
continuous one and a `uint64_t` for a discrete one, where a `double` would be cut to a whole number and a negative
one has no meaning. So are the density of a continuous one, `pdf` and `log_pdf`, and the mass of a discrete one,
`pmf` and `log_pmf`, and the parameters (`sd()`, `df()`, `trials()`). A function that calls them asks for them
beside the family with the argument it passes, or takes the classes it knows.

## Implications

`distribution` implies nothing and is implied by nothing.

## Provider

None. Each member computes its functions in the library from formulas of its own, and they share the shape of a
call, not a body.

## Value

None. Nothing in the library keeps a distribution whose kind it does not know, and a test of hypotheses takes the
function it compares with.

## The form of a function

- A function over any distribution takes the full class, `const req::declares<math::family::distribution> auto& d`,
  and calls `d.quantile(p)` and the other members: the class's own runs, a static call, and nothing is made at the
  call. What it gives of `quantile`, `isf` and `sample` is converted to the type the function works in,
  `double(d.quantile(0.05))`, where it takes both kinds.
- A test checks membership with `static_assert(req::declares<T, math::family::distribution>)`, and its negation for
  a type outside the family: [zipf](../zipf/README.md), a class of the program with the five members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<math::family::distribution>;`, and the five members of
the contract's shape; every function of the form above takes it then.

## Satisfied by

- the continuous ones: [normal](../normal.md), [lognormal](../lognormal.md), [uniform](../uniform.md),
  [exponential](../exponential.md), [gamma_dist](../gamma_dist.md), [beta_dist](../beta_dist.md),
  [chi_squared](../chi_squared.md), [student_t](../student_t.md), [fisher_f](../fisher_f.md);
- the discrete ones: [binomial](../binomial.md), [poisson](../poisson.md);
- a class derived from one of them, which finds its line;
- a class with the line and the five members.

Not by [zipf](../zipf/README.md) or [weighted_index](../weighted_index/README.md), which only draw, nor by a
statistic of data ([t_digest](../t_digest.md)), nor by a class with the same members and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

// Any distribution: the mean and the middle 90 %
void interval(const req::declares<math::family::distribution> auto& d) {
    println("mean {:.2f}: {:.2f} to {:.2f}", d.mean(), double(d.quantile(0.05)),
            double(d.quantile(0.95)));
}

int main() {
    interval(math::normal(100, 15));
    interval(math::poisson(20));
    interval(math::student_t(5));
    println("{} {}", req::declares<math::binomial, math::family::distribution>,
            req::declares<math::zipf, math::family::distribution>);
}
```

Output:

```text
mean 100.00: 75.33 to 124.67
mean 20.00: 13.00 to 28.00
mean 0.00: -2.02 to 2.02
true false
```

## See also

- [The families of math](README.md)
- [normal](../normal.md), [binomial](../binomial.md): a continuous and a discrete member
- [ks_test](../ks_test.md), [chi_squared_test](../chi_squared_test.md): the tests against a distribution
- [random](../random/README.md): what `sample` draws from
- [req::declares](../../core/req/declares.md)
