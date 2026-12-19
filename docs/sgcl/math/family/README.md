[sgcl](../../README.md) › [math](../README.md) › family

# sgcl::math::family

```cpp
#include <sgcl/math/family.h>   // namespace sgcl::math::family; or <sgcl/math.h>

namespace sgcl::math::family {
    struct distribution;          // mean(), variance(), quantile(p), isf(q), sample(r)
    struct vec;                   // x, y; V{x, y, …}; dot(v), v - v, v / k, length(), normalized()
    struct mat;                   // columns; m * m, transposed(), data(), M::identity()
    struct rectangle;             // x, y; is_empty(), right(), bottom(), contains(r), intersects(r)
    struct bezier;                // at(t), derivative(t), split(t), bounds(), flatten()
    struct eigen_decomposition;   // ok(), values(), vectors()
    struct factorization;         // solve(b)
    struct accumulator;           // merge(other), count()
}
```

The families of math say which classes of the module do one thing with one meaning: the probability
distributions, the vectors of floats, the small matrices of floats, the rectangles along the axes, the Bézier
curves, the eigenproblems, the factorizations that solve a system and the statistics of numbers added one at a
time. A **family** is a declaration and a contract, never a base class ([the families of
core](../../core/family/README.md)): its tag is an empty type in `sgcl::math::family`, and a class says which family
it belongs to in one line in its body:

`using families = sgcl::families<math::family::vec>;`

Each tag carries its contract, the members the family requires of the full class, and a function that takes any
member asks for the declaration and the contract together, [req::declares](../../core/req/declares.md). Membership
is nominal: a class with the methods and no line is not a member, and one that lists a family without its members
is refused where it is passed, the error saying that the family's contract is not met. No family implies another, and
none has a value: the eight are **static**. A distribution, a vector, a matrix, a rectangle and a curve are asked a
question per value, a factorization solves per right-hand side and an accumulator takes a value per observation, so a
function over any member takes the full class and calls the contract's members by name; the class's own method is the
one that runs, a static call, and nothing is made at the call.

A **provider**, `mixin::<name><D>` ([the mixins of math](../mixin/README.md)), is where a family's shared code
lives: [mixin::vec](../mixin/vec/README.md) gives a vector its lengths, its distance and its direction over the
class's own `dot`, `-` and `/`, [mixin::mat](../mixin/mat/README.md) a small matrix its identity and its floats over
its columns, and [mixin::rectangle](../mixin/rectangle/README.md) a rectangle the two questions asked of another
over its edges. A class derives the provider it wants and keeps the line that declares its family; a provider
declares nothing. The other five families have no provider: the formulas of a distribution, the degree of a curve
and the results of a decomposition follow the member, which computes them in its own way.

## The rules

- **One line declares.** A class lists the family of math it belongs to in its own `using families =
  sgcl::families<…>;`, the first line of its body or after its first `public:`, and has the contract's members
  under the contract's names. The line is an alias, not a base: it adds no subobject, changes no size and no layout
  (a `vec3` stays twelve bytes, a factorization one word), and costs nothing at run time.
- **The static form.** A function over any member takes the full class:
  `const req::declares<math::family::distribution> auto&` to ask a distribution, and the same for the other
  families; an accumulator by `req::declares<math::family::accumulator> auto&` where it merges into one; and a
  template parameter, `template<class V> requires req::declares<V, math::family::vec>`, where the arguments and the
  result are of one class, as [lerp](../lerp.md) has it.
- **One class at a time.** What a member takes of its family is of its own class: `vec2().distance(vec3())`,
  `rect().contains(int_rect())` and `summary().merge(t_digest())` do not compile, nor does `==` between two classes
  of one family.
- **The cost is the class's.** A call through the family's form is a static call of the class's own method or of
  its provider's, inline where that one is: nothing is made, kept or looked up at the call, and the line and the
  contract cost nothing at run time.
- **No value.** Nothing in the library keeps a distribution, a vector or a statistic whose type it does not know,
  and an indirect call would cost a question of a vector more than its answer.
- **A class of the program.** A class joins a family by the line and the contract's members, with or without the
  provider; every function of the form above takes it then as it takes the library's. A type the program cannot
  change joins through one specialization of `sgcl::family_traits<T>` with its `families` line.
- **A derived class** inherits the line of its base: it is a member where it still meets the contract. A class
  derived from a rectangle, a distribution, a factorization, an eigenproblem or an accumulator is one; a class
  derived from a vector, a small matrix or a curve is not, since its difference, its product or its halves are
  of the base's class, and `math::lerp<math::vec2>(a, b, t)` names the class two of them convert to.
- **A test** checks membership with `static_assert(req::declares<T, math::family::vec>)`, and its negation for a
  type outside the family: a class with the methods and no line, a class with the line and a member missing.

## Families

The tags of math, each with its page: the contract as a table, the provider, the members, and the form a function
and a test take.

| Family | Header | Description |
|---|---|---|
| [accumulator](accumulator.md) | `family.h` | a statistic of numbers added one at a time and merged: `summary`, `paired_summary`, `t_digest`, `histogram` |
| [bezier](bezier.md) | `family.h` | a Bézier curve of the plane: `quadratic_bezier`, `cubic_bezier` |
| [distribution](distribution.md) | `family.h` | a probability distribution: the eleven of `distributions.h` |
| [eigen_decomposition](eigen_decomposition.md) | `family.h` | the eigenvalues and eigenvectors of a square matrix: `eigen`, `eigen_symmetric` |
| [factorization](factorization.md) | `family.h` | a matrix factored once that solves A x = b: `lu`, `cholesky`, `qr`, `svd` |
| [mat](mat.md) | `family.h` | a small matrix of floats, column-major: `mat3`, `mat4`; the provider `mixin::mat` |
| [rectangle](rectangle.md) | `family.h` | a rectangle along the axes: `rect`, `int_rect`; the provider `mixin::rectangle` |
| [vec](vec.md) | `family.h` | a vector of floats: `vec2`, `vec3`, `vec4`; the provider `mixin::vec` |

## What each class declares

| Class | Declares |
|---|---|
| [beta_dist](../beta_dist.md), [binomial](../binomial.md), [chi_squared](../chi_squared.md), [exponential](../exponential.md), [fisher_f](../fisher_f.md), [gamma_dist](../gamma_dist.md), [lognormal](../lognormal.md), [normal](../normal.md), [poisson](../poisson.md), [student_t](../student_t.md), [uniform](../uniform.md) | `distribution` |
| [cholesky](../cholesky/README.md), [lu](../lu/README.md), [qr](../qr/README.md), [svd](../svd/README.md) | `factorization` |
| [cubic_bezier](../cubic_bezier.md), [quadratic_bezier](../quadratic_bezier.md) | `bezier` |
| [eigen](../eigen/README.md), [eigen_symmetric](../eigen_symmetric/README.md) | `eigen_decomposition` |
| [histogram](../histogram.md), [paired_summary](../paired_summary.md), [summary](../summary.md), [t_digest](../t_digest.md) | `accumulator` |
| [int_rect](../int_rect.md), [rect](../rect.md) | `rectangle` |
| [mat3](../mat3.md), [mat4](../mat4.md) | `mat` |
| [vec2](../vec2.md), [vec3](../vec3.md), [vec4](../vec4.md) | `vec` |

[error](../error/README.md), [parse_error](../parse_error/README.md) and [cycle_error](../cycle_error/README.md) declare
[sgcl::family::error](../../core/family/error.md), the family of the library's errors. Of no family of math, each for
its reason: [matrix](../matrix/README.md), doubles row-major of any shape; [quaternion](../quaternion.md), a
rotation, whose `normalized` of zero is the identity; [point](../point.md), a place rather than a quantity;
[size](../size.md), [affine](../affine.md), [easing](../easing.md) and [zipf](../zipf/README.md).

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [the mixins of math](../mixin/README.md): the providers
- `tests/math/families.cpp`: every member, the families both ways, every operation through the family's form
