[sgcl](../README.md) › math

# sgcl::math

```cpp
#include <sgcl/math.h>   // namespace sgcl::math
```

Numbers that the language does not have, and randomness that the standard library gives in a shape nobody
wants: whole numbers of any size, fractions of them and decimals of any precision, and a generator with the
questions a program asks of one. What Go has in `math/big` and `math/rand/v2`, and Java in `BigDecimal`, as values
with the manners of an `int`: `a * 2 + 1`, `a < 10`, `third * 3 == 1`, `price * 3`, `r.next_int(1, 7)`. And the
plane's shapes and transforms and the small algebra of a 3D scene, in floats as a user interface, SVG and a GPU take
them: points, sizes, rectangles, affine transforms, vectors, matrices and quaternions; Bézier curves, interpolation
and the timing functions of animations; the Fourier transform; binary floating point of any precision; statistics,
streaming and of a whole sequence; the order of a graph of dependencies; amounts of money in their currencies.
And the numerics of scipy in C++: dense
linear algebra on any 2-D view of doubles (a matrix, its products, LU, Cholesky, QR, the SVD and the eigenproblems),
the special functions and probability distributions of statistics, the tests of hypotheses, roots and minima of
one variable and of many, least squares, integrals and ordinary differential equations.

The idea under the numbers is the one under [string](../core/string/README.md): an immutable object on the managed
heap, shared by copying a word, and nothing on the heap at all for a value that fits in `int64_t`. A copy is a copy,
an operator gives a new value, and the arithmetic never overflows and never rounds. The dense
[matrix](matrix/README.md) of doubles is a value of another kind: it owns its elements as a
[vector](../core/vector/README.md) does, a copy copies them, and a view of it shares them on request.

The module's headers depend on [core](../core/README.md) and on [txt](../txt/README.md) (for
[txt::format](../txt/format.md)) and on nothing else, never on `concurrent`, `async` or [io](../io/README.md), so
that `encoding` (ASN.1) and `crypto` (the public keys of X.509) are built on it. Inside the library, the matrix
product splits a large product over the scheduler's workers ([async::parallel_for](../async/parallel_for.md)), as
crypto's Argon2 does; nothing of that shows in a header. The index of the whole interface
is [the modules](../README.md).

## The rules

**A number is a value.** `big_integer` behaves as `int` does: operators, conversions from any whole number,
comparisons, a copy that is a copy. A copy never changes with the value it was taken from: `a += b` means
`a = a + b`, and the old value is still whole for whoever else holds it; only a value nobody else has, the result
of an operation not copied since, is written in place by `+=`, `-=` and `*=` by a small value, which is where Go
reuses its receiver. A `big_integer`, a `rational`, a `decimal`, a `big_float` and a `money` hold a `tracked_ptr`, so they live where one may: on a
stack, in a managed object, in a container of the library ([The rules](../core/README.md#the-rules) of core); a
`random`, the shapes, the vectors and the small matrices of floats (`mat3`, `mat4`), the distributions, the results
of the tests, the options of the solvers and an `error` hold no pointer and live anywhere; an `fft` plan, a
`matrix`, the factorizations (`lu` … `eigen`), an `optimum`, a `graph`, a `topological_sorter`, a `cycle_error`, a
`histogram`, a `t_digest` and a `weighted_index` hold one and live where a `tracked_ptr` may.

**An error of the program throws, an error of data does not.** A division by zero, a negative shift, a NaN made into a
number, a base outside 2 to 36, a bound of zero for `next_int` are mistakes of the code that asked, and throw
(`domain_error`, `invalid_argument`, `length_error`, `out_of_range`) where Go panics and `int` would be undefined. In
linear algebra, shapes that do not fit together are the program's mistake (`invalid_argument` naming them); a singular
matrix, one that is not positive definite, an iteration that does not converge are facts about the numbers and come
back as an `expected` whose [error](error/README.md) has a code ([errc](errc.md)) and a sentence, or as `ok()` false,
and every iteration is bounded, so NaN and infinity give NaN or an error, never an endless loop; the quadratures,
the ODEs and the solvers answer with the same error. Text that is not a number is a fact about the text and comes back as an
[expected](../core/expected/README.md) whose [parse_error](parse_error/README.md) says where the reading stopped
(`offset()`) and why (`message()`); it, [error](error/README.md) and [cycle_error](cycle_error/README.md) declare
[family::error](../core/family/error.md), the family of the library's errors. A text the program itself writes is constructed, `math::big_integer p("1157…")`,
and throws when it is wrong; a text from outside is parsed.

**One road to each thing.** `/` and `%` are C++'s; the one other division modular arithmetic wants is `mod`.
There is one generator and no function of a hidden global one: make a `random` and ask it.

**Values in and out by span.** A function that only reads a sequence of values — a sample of the statistics and
the tests, a right-hand side, the start of a solver, the weights of `random`, the bytes of a number — takes
`span<const double>` (`span<const float>`, `span<const byte>`), and one that writes into the caller's memory — the
transforms of `fft` in place, `random::next_bytes`, `mat4::apply` — takes `span<double>` (or of its element). Any
contiguous memory passes without a copy: an array on the stack, a `std::vector`, a
[vector](../core/vector/README.md), a [slice](../core/slice/README.md). Nothing keeps the span past the call: a
result is the function's own (a `vector<double>`, a `matrix`), and a type made from one (`histogram`,
`weighted_index`) copies what it keeps. The callbacks of the solvers (`objective`, `gradient`, `residuals`,
`jacobian`, `ode_function`) are given spans of the solver's own memory (`jacobian` also a view of the matrix it
fills), valid for the call.

**Not for secrets.** Nothing in `big_integer` takes the same time whatever the value (the length of a number, its
fast paths and the corrections of the division all show), and a `random` is keyed from a number or copied at
will. A private key, a signature and the choosing of a prime for a key belong to `crypto`, which has types of its
own for them; `big_integer` may carry what is public (a modulus, a serial number, an INTEGER of DER). Neither Go's
`math/big` nor its `math/rand` is for secrets either.

**Families by declaration.** The types that do one thing with one meaning — the vectors, the small matrices, the
rectangles, the Bézier curves, the distributions, the factorizations, the eigenproblems and the streaming
statistics — say so in one line in their body, `using families = sgcl::families<…>;`, naming a tag of
`math::family` with its contract ([the families of math](family/README.md)), and a function that takes any of them
asks for the family by [req::declares](../core/req/declares.md):
`const req::declares<math::family::distribution> auto&`, or
`template<class V> requires req::declares<V, math::family::vec>` where the arguments and the result are of one
class, as [lerp](lerp.md) has it. Membership is nominal: a type passes because it declared itself and meets the
family's contract, and a type with the same members and no line is refused in one line at the call; a class of the
program with the line and the contract passes as the library's do. Three families have a
[provider](mixin/README.md) that carries what their members share — the lengths of a vector, the identity and the
floats of a matrix, the two questions one rectangle asks of another —; the other five have none. Every family is
static: the call is the class's own, with nothing made at it.

**Its own implementation, from the specification.** The algorithms are written from Knuth (TAOCP vol. 2: 4.3.1
for the division, 4.3.3 for Karatsuba and Toom, 4.5.2 for Lehmer's gcd), Möller and Granlund (division by an
invariant integer), Bodrato and Zanoni (the interpolation of Toom-3), Burnikel and Ziegler and Brent and
Zimmermann's Modern Computer Arithmetic (the recursive division and the conversions), Montgomery (multiplication
without division), Baillie and Wagstaff (the Lucas test), Marsaglia and Tsang (the ziggurat method), Hörmann (the
transformed rejection of the Poisson and the binomial draws) and the C2SP specification of ChaCha8Rand. The numerics
from Golub and Van Loan's Matrix Computations (the factorizations, the
SVD, the eigenproblems, balancing after Parlett and Reinsch), Goto and van de Geijn (the packed product), Higham
(the condition estimate), the DLMF (the continued fractions of the incomplete gamma and beta functions), Temme's
uniform expansions, Wichura's layout of AS 241 with coefficients fitted for the library, Loader (the binomial and
Poisson masses), Marsaglia, Tsang and Wang and Hodges (the Kolmogorov–Smirnov distributions), Brent's methods of
1973 as their idea, Nelder and Mead, Nocedal, Moré and Nielsen (the minimizers), Piessens and others' QUADPACK as
the idea of the adaptive quadrature, Wynn, Takahasi and Mori, and Dormand and Prince with Hairer, Nørsett and
Wanner (the ODEs). Python's `int`, Go's `math/big` and Go's `math/rand/v2`, numpy, scipy, mpmath and gonum are
oracles in the tests and the benchmarks and nowhere else.

The tests are `tests_math`, one program (`ctest -R math`, or the target alone). The oracle for `big_integer` is
Python's `int`: `tools/math_vectors.py` writes `tests/math/vectors.h`, every operation over every pair of named
operands (the edges of `int64_t` and one either side, `2^64k` and one either side, limbs of all ones and of zeros,
all four combinations of signs) and over random operands of 1 to 40 limbs; divisions that take the rare add-back
step of Knuth's algorithm, each confirmed to take it by a model of the algorithm in the generator; the ties of
`to_double`; text in every base. The fast algorithms have oracles of two kinds: `tools/math_vectors.py fast`
writes `tests/math/fast_vectors.h`, the answers of Python for products, squares and divisions of up to a hundred
thousand limbs and for conversions of up to a million digits, whose operands both sides make from the same seeds;
and the schoolbook algorithms themselves, which every fast road must agree with when the thresholds are lowered
to a few limbs, so that each is taken on small numbers, and at the thresholds as shipped. The number theory is
checked against Python's `math` (`tools/math_vectors.py number`: `pow`, `isqrt`, `gcd`, `lcm`, `pow(a, e, m)`,
`pow(a, -1, m)`, `factorial`, `comb`), and `is_probable_prime` against Go's `ProbablyPrime`
(`tools/math_primes_oracle.go`), against a sieve below 2^16, and against the pseudoprimes of the literature:
Carmichael numbers, strong pseudoprimes to base 2 and to every prime base up to 41, the squares of the Wieferich
primes, strong Lucas pseudoprimes, each half of Baillie–PSW shown to pass the other's liars and to fail its own.
`rational` is checked against Python's `fractions.Fraction` and `float` (`tools/math_vectors.py rational`): the
four operations and the order over pairs of named and random fractions, `floor` and `ceil`, the double nearest a
fraction at the ties of the normal and the subnormal range and at the edges, the fraction a double is, parsing;
`to_decimal` against the definition of rounding half away from zero. `decimal` is checked against Python's
`decimal` (`tools/math_vectors.py decimal`), which is libmpdec, in contexts of the largest precision for the exact
operations and of the precision asked for the others: the representation — the unscaled part and the scale — of
every sum, difference, product, remainder and quotient over pairs of named and random values, the division to
digits and the rounding to digits and places in each of the seven modes, square roots, the text both ways, the
doubles both ways; the division to a scale and the rounding of fractions against Python's `fractions` and the
definitions of the modes; and a fuzzing harness holds it against libmpdec itself. The laws of arithmetic are checked over
thousands of random operands besides, and `big_integer` is exercised under a collector running in a loop, with a
count of the pages left when the numbers are gone. For `random` the first test is the C2SP specification's own
sample output; `tools/math_oracle.go` writes `tests/math/random_vectors.h` from Go's `math/rand/v2`; the
distributions are held to their shapes by chi-square and Kolmogorov–Smirnov tests on fixed seeds, and to the
values `random(42)` gave when they were written down. The linear algebra is checked against numpy, scipy and mpmath
(`tools/linalg_oracle.py`: products, factorizations, solutions, singular values and eigenvalues, nearly scalar,
graded, subnormal and badly balanced matrices among them, with the work counted as it grows with n); the special
functions and the distributions against mpmath at 50 digits (`tools/special_oracle.py`), the bound of each stated
relative to the function's condition; the tests of hypotheses against scipy (`tools/stats_oracle.py`);
Levenberg–Marquardt against the certified values of NIST's nonlinear regression problems (`tools/nist_vectors.py`);
the root finder and the minimizer against mpmath's roots and scipy's call counts; the quadratures and the ODEs
against exact values and scipy. Fuzzing harnesses hold the matrix's text to `parse(to_string(m)) == m` and the
special functions to their identities and round trips.

## Functions

| Function | Header | Description |
|---|---|---|
| [beta_inc](beta_inc.md) | `special.h` | the regularized incomplete beta function I_x(a, b), each tail to its relative precision |
| [beta_inc_inv](beta_inc_inv.md) | `special.h` | the x with I_x(a, b) = p |
| [chi_squared_independence](chi_squared_independence.md) | `hypothesis.h` | Pearson's χ² test of a contingency table's independence |
| [chi_squared_test](chi_squared_test.md) | `hypothesis.h` | Pearson's χ² test of goodness of fit |
| [convolve](convolve.md) | `fft.h` | the linear convolution of two sequences, directly or by real transforms |
| [determinant](determinant.md) | `linalg.h` | det A in one line, by LU |
| [digamma](digamma.md) | `special.h` | ψ(x) = Γ′(x)/Γ(x) |
| [dot](dot.md) | `linalg.h` | the dot product of two vectors (NEON) |
| [erf_inv](erf_inv.md) | `special.h` | the inverse error function |
| [erfc_inv](erfc_inv.md) | `special.h` | the inverse complementary error function, full precision down to the least subnormal |
| [find_root](find_root.md) | `optimize.h` | a root in a bracket: bisection with inverse quadratic and secant steps, scipy's `brentq` |
| [gamma_p](gamma_p.md) | `special.h` | the regularized lower incomplete gamma function P(a, x) |
| [gamma_p_inv](gamma_p_inv.md) | `special.h` | the x with P(a, x) = p |
| [gamma_q](gamma_q.md) | `special.h` | the upper one Q(a, x), on its own |
| [gamma_q_inv](gamma_q_inv.md) | `special.h` | the x with Q(a, x) = q |
| [integrate](integrate.md) | `integrate.h` | adaptive Gauss–Kronrod quadrature with extrapolation, infinite bounds, scipy's `quad` |
| [integrate_singular](integrate_singular.md) | `integrate.h` | the tanh–sinh rule for integrands singular at an end |
| [inverse](inverse.md) | `linalg.h` | A⁻¹ in one line, by LU |
| [inverse_lerp](inverse_lerp.md) | `interpolation.h` | where a value lies from a to b, `(v − a)/(b − a)` |
| [ks_test](ks_test.md) | `hypothesis.h` | the Kolmogorov–Smirnov tests of one sample and of two, exact p-values where they can be |
| [lbfgs](lbfgs.md) | `optimize.h` | a minimum of a smooth function of many variables with its gradient, L-BFGS |
| [least_squares](least_squares.md) | `linalg.h` | the least-squares solution of any system, QR with pivoting or the SVD, numpy's `lstsq` |
| [lerp](lerp.md) | `interpolation.h` | the value a fraction of the way from a to b: numbers, points, vectors |
| [levenberg_marquardt](levenberg_marquardt.md) | `optimize.h` | nonlinear least squares, Levenberg–Marquardt with Moré's scaling |
| [log1pmx](log1pmx.md) | `special.h` | ln(1 + x) − x without cancellation |
| [log_beta](log_beta.md) | `special.h` | ln B(a, b) without cancellation |
| [mann_whitney](mann_whitney.md) | `hypothesis.h` | the Mann–Whitney U test, exact without ties up to 30 values a sample |
| [mean](mean.md) | `statistics.h` | the arithmetic mean of a sequence, from a compensated sum |
| [median](median.md) | `statistics.h` | the middle of a sequence, or the mean of the two in the middle |
| [minimize](minimize.md) | `optimize.h` | a minimum in an interval: golden section with parabolic steps |
| [mode](mode.md) | `statistics.h` | the most common value, the first of a tie |
| [nelder_mead](nelder_mead.md) | `optimize.h` | a minimum of many variables without derivatives, the simplex of Nelder and Mead |
| [newton](newton.md) | `optimize.h` | a root by Newton's iteration, kept in the bracket its steps find |
| [norm](norm.md) | `linalg.h` | the 2-norm of a vector without overflow; the Frobenius, 1, ∞ and spectral norms of a matrix |
| [quantile](quantile.md) | `statistics.h` | a quantile of a sequence, linear between the order statistics (R's type 7) |
| [rank](rank.md) | `linalg.h` | the numerical rank by an SVD, an error for NaN or infinity |
| [smoothstep](smoothstep.md) | `interpolation.h` | GLSL's smoothstep, a step with no slope at its ends |
| [solve](solve.md) | `linalg.h` | x of A x = b in one line, by LU |
| [solve_ode](solve_ode.md) | `integrate.h` | y′ = f(t, y) at given times by Dormand–Prince 5(4), scipy's `solve_ivp` |
| [t_test](t_test.md) | `hypothesis.h` | Student's t tests: one sample, two samples by Welch's or the pooled variance |
| [t_test_paired](t_test_paired.md) | `hypothesis.h` | the paired t test |

## Classes

| Class | Header | Description |
|---|---|---|
| [affine](affine.md) | `geometry.h` | an affine transform of the plane, SVG's `matrix(a, b, c, d, e, f)`: translation, scaling, rotation, skew, composed as matrices, `inverse`, `apply` to a point or a rectangle |
| [beta_dist](beta_dist.md) | `distributions.h` | the beta distribution: density, cdf, sf, quantile, isf, moments, a draw |
| [big_float](big_float/README.md) | `big_float.h` | a binary floating-point number of any precision, as Go's `big.Float`: the precision and the rounding on the value, each result rounded once, ±0 and ±infinity, no NaN; parse decimal and hexadecimal, the shortest text that reads back and Go's formats, exact conversions to fractions and decimals |
| [big_integer](big_integer/README.md) | `big_integer.h` | a whole number of any size with the manners of an `int`: the operators, `/` cut towards zero and `mod` never negative, the bits in two's complement, text in the bases 2 to 36, bytes, the literal `_big`, `txt::format`; `pow`, `sqrt`, `gcd`, `lcm`, `mod_pow`, `mod_inverse`, `is_probable_prime`, `factorial`, `binomial`; sixteen bytes, a value within `int64_t` allocating nothing |
| [binomial](binomial.md) | `distributions.h` | the binomial distribution, n to 2^53 |
| [chi_squared](chi_squared.md) | `distributions.h` | the χ² distribution |
| [cholesky](cholesky/README.md) | `linalg.h` | A = L Lᵀ of a symmetric positive definite matrix, blocked; its failure the test of definiteness |
| [complex\<T\>](aliases.md) | `aliases.h` | the standard's `std::complex<T>` under the module's name: the elements of `fft`'s transforms, the eigenvalues and eigenvectors of `eigen` |
| [cubic_bezier](cubic_bezier.md) | `bezier.h` | a cubic Bézier curve of the plane: `at`, `derivative`, `split`, tight `bounds`, `flatten` within a tolerance (Wang's formula), `length` |
| [cycle_error](cycle_error/README.md) | `graph.h` | why a graph has no order: the nodes of one of its cycles |
| [decimal](decimal/README.md) | `decimal.h` | a decimal number of any precision with a scale, as Java's `BigDecimal` and PostgreSQL's `NUMERIC`: `+`, `-`, `*` exact; `div`, `div_precision`, `sqrt`, `rescale`, `round_precision` with a [rounding](../core/rounding.md); NaN and ±Infinity as PostgreSQL has them; text plain and scientific, doubles exactly and shortest, fractions; a value of up to eighteen digits allocating nothing |
| [easing](easing.md) | `interpolation.h` | a timing function of an animation as a value: CSS's `cubic-bezier()` (`bezier`) and `steps()`, its keywords and the named set of easings.net |
| [eigen](eigen/README.md) | `linalg.h` | the eigenvalues and eigenvectors of a general matrix: balancing, Hessenberg, Francis's double shift |
| [eigen_symmetric](eigen_symmetric/README.md) | `linalg.h` | the eigenvalues and orthonormal eigenvectors of a symmetric matrix |
| [error](error/README.md) | `error.h` | why linear algebra, a quadrature, an ODE or a solver gave no result: a code ([errc](errc.md)) and a sentence naming the function |
| [exponential](exponential.md) | `distributions.h` | the exponential distribution of a rate |
| [fft](fft/README.md) | `fft.h` | a plan for the discrete Fourier transform of one length, any length: complex and real, double and float, in place; Stockham radix 4/2/3/5 on NEON, Bluestein for other primes |
| [fisher_f](fisher_f.md) | `distributions.h` | Fisher's F distribution |
| [gamma_dist](gamma_dist.md) | `distributions.h` | the gamma distribution of a shape and a scale |
| [graph](graph/README.md) | `graph.h` | a directed graph of named nodes in the sense of dependencies: a topological order (Kahn's, fixed ties) or its cycle, the strongly connected components (Tarjan's) |
| [histogram](histogram.md) | `statistics.h` | counts over fixed buckets, Prometheus's: linear and exponential buckets, merge, histogram_quantile |
| [int_point](int_point.md) | `geometry.h` | a point of whole numbers: a pixel, a cell |
| [int_rect](int_rect.md) | `geometry.h` | a rectangle of whole pixels, the members of `rect` with edges in 64 bits |
| [int_size](int_size.md) | `geometry.h` | a width and a height in whole numbers |
| [integral](integral.md) | `integrate.h` | a quadrature's value, its error's estimate and its calls |
| [lognormal](lognormal.md) | `distributions.h` | the distribution of e^X for a normal X |
| [lu](lu/README.md) | `linalg.h` | PA = LU with partial pivoting, blocked: solves, the determinant, the inverse, the condition's estimate |
| [mat3](mat3.md) | `algebra.h` | a 3×3 matrix of floats, column-major: products, `transposed`, `determinant`, `inverse`, from an `affine` |
| [mat4](mat4.md) | `algebra.h` | a 4×4 matrix of floats, column-major: `translation`, `scaling`, `rotation`, `look_at`, `perspective`, `orthographic` (right-handed, depth 0 to 1), products and a batch `apply` on NEON, `inverse` |
| [matrix](matrix/README.md) | `matrix.h` | a dense matrix of doubles, row-major, a value: products packed for NEON and split over the workers, a text form |
| [minimum](minimum.md) | `optimize.h` | a minimum of one variable: the position, the value, the iterations |
| [money](money/README.md) | `money.h` | an amount of a currency, Fowler's Money and JSR 354's `MonetaryAmount`: a `decimal` and a `txt::currency`, arithmetic within one currency (two currencies throw), `div` and `round` to the currency's digits half-even, `round_cash`, `allocate` and `split` into parts that sum exactly, `convert` at the program's rate, the text `"12.50 PLN"` in every format, `format` in a locale |
| [normal](normal.md) | `distributions.h` | the normal distribution, its tails to 1e-300 |
| [ode_options](ode_options.md) | `integrate.h` | the tolerances and the bounds of `solve_ode` |
| [optimize_options](optimize_options.md) | `optimize.h` | the tolerance and the bounds of the minimizers of many variables |
| [optimum](optimum.md) | `optimize.h` | a minimum of many variables: the point, the value, the work, whether it converged |
| [paired_summary](paired_summary.md) | `statistics.h` | covariance, correlation and the least-squares line of pairs, streaming and mergeable |
| [parse_error](parse_error/README.md) | `parse_error.h` | why a text did not read as a number: the byte where the reading stopped and a sentence |
| [point](point.md) | `geometry.h` | a point of the plane in floats, with the arithmetic of a vector |
| [poisson](poisson.md) | `distributions.h` | the Poisson distribution, its mean to 2^62 |
| [qr](qr/README.md) | `linalg.h` | A P = Q R by Householder reflections, with column pivoting on request: least squares, the rank |
| [quad_options](quad_options.md) | `integrate.h` | the tolerances and the bound of the quadratures |
| [quadratic_bezier](quadratic_bezier.md) | `bezier.h` | a quadratic Bézier curve of the plane, the members of `cubic_bezier` and `to_cubic` |
| [quaternion](quaternion.md) | `algebra.h` | a rotation of 3D space: `from_axis_angle`, Hamilton's product, `rotate`, `slerp`, `to_mat3`, `to_mat4` |
| [random](random/README.md) | `random.h` | a generator, ChaCha8Rand with the stream of Go's `ChaCha8` from the same key, and what is asked of it: `next_int`, `next_double`, `next_normal`, `next_exponential`, `next_bytes`, `shuffle`, `pick`, `permutation`; a uniform random bit generator of the standard's for everything else |
| [rational](rational/README.md) | `rational.h` | a fraction of two `big_integer`s, always in lowest terms: exact arithmetic with the operators, `pow` with a negative exponent, `floor`, `ceil`; `parse` of `"3/4"` and of decimals, `rational(double)` exactly, `to_double` rounded once, `to_decimal` half away from zero |
| [rect](rect.md) | `geometry.h` | a rectangle of the plane in floats, x, y, width and height, half-open: `contains`, `intersects`, `intersection`, `united`, `inflated`, `rounded_out` |
| [size](size.md) | `geometry.h` | a width and a height in floats |
| [solve_options](solve_options.md) | `optimize.h` | the tolerance and the bound of the solvers of one variable |
| [student_t](student_t.md) | `distributions.h` | Student's t distribution |
| [summary](summary.md) | `statistics.h` | count, mean, variance, skewness, kurtosis, min, max of numbers added one at a time, mergeable |
| [svd](svd/README.md) | `linalg.h` | A = U Σ Vᵀ by Golub and Kahan's method: the rank, the pseudo-inverse, the minimum-norm solution |
| [t_digest](t_digest.md) | `statistics.h` | streaming quantiles and the cdf in bounded memory, Dunning's merging t-digest, mergeable |
| [test_result](test_result.md) | `hypothesis.h` | a test's statistic, p-value and degrees of freedom |
| [topological_sorter](topological_sorter/README.md) | `graph.h` | the order of a graph handed out as the work is done, Python's `graphlib.TopologicalSorter`: `ready`, `done`, `active` |
| [uniform](uniform.md) | `distributions.h` | the continuous uniform distribution |
| [vec2](vec2.md) | `algebra.h` | a vector of two floats: the operators, `dot`, `cross`, `length`, `normalized` |
| [vec3](vec3.md) | `algebra.h` | a vector of three floats: the operators, `dot`, `cross`, `length`, `normalized` |
| [vec4](vec4.md) | `algebra.h` | a vector of four floats, homogeneous coordinates or a colour |
| [weighted_index](weighted_index/README.md) | `random.h` | weights made once into Walker's alias table: an index in proportion to them in constant time |
| [zipf](zipf/README.md) | `random.h` | the Zipf distribution of Go's `rand.Zipf`, (v + k)^-s over 0 … imax |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [alternative](alternative.md) | `hypothesis.h` | the hypothesis against the null: two-sided, less, greater |
| [errc](errc.md) | `error.h` | why a computation gave no result: singular, not positive definite, no convergence, not finite, … |
| [matrix_norm](matrix_norm.md) | `linalg.h` | which norm of a matrix: Frobenius, one, infinity, spectral |
| [step_position](step_position.md) | `interpolation.h` | where the jumps of `easing::steps` fall, CSS's step positions |

## Mixins

The providers ([the mixins of math](mixin/README.md), `namespace sgcl::math::mixin`).

| Mixin | Header | Description |
|---|---|---|
| [mat](mixin/mat/README.md) | `mixin/mat.h` | `identity`, `data` of a small matrix of floats — `mat3`, `mat4` |
| [rectangle](mixin/rectangle/README.md) | `mixin/rectangle.h` | `contains` of a rectangle, `intersects` — `rect`, `int_rect` |
| [vec](mixin/vec/README.md) | `mixin/vec.h` | `length_squared`, `length`, `distance`, `normalized` — `vec2`, `vec3`, `vec4` |

## Families

What a class of the library declares in its `families` line and what a function asks of it
([the families of math](family/README.md), `namespace sgcl::math::family`); a test checks a member with
`req::declares<T, math::family::x>`.

| Family | Header | Description |
|---|---|---|
| [accumulator](family/accumulator.md) | `family.h` | a statistic of numbers added one at a time and merged: `merge`, `count` |
| [bezier](family/bezier.md) | `family.h` | a Bézier curve of the plane: `at`, `derivative`, `split`, `bounds`, `flatten` |
| [distribution](family/distribution.md) | `family.h` | a probability distribution: `mean`, `variance`, `quantile`, `isf`, `sample` |
| [eigen_decomposition](family/eigen_decomposition.md) | `family.h` | the eigenvalues and eigenvectors of a square matrix: `ok`, `values`, `vectors` |
| [factorization](family/factorization.md) | `family.h` | a matrix factored once that solves A x = b: `solve` |
| [mat](family/mat.md) | `family.h` | a small matrix of floats, column-major: `columns`, `*`, `transposed`, `data`, `identity` |
| [rectangle](family/rectangle.md) | `family.h` | a rectangle along the axes: `x`, `y`, the edges, `is_empty`, `contains`, `intersects` |
| [vec](family/vec.md) | `family.h` | a vector of floats: `x`, `y`, `dot`, `-`, `/`, `length`, `normalized` |

## See also

- [Benchmarks](benchmarks.md): `big_integer` against Go's `math/big`, `random` against Go's `math/rand/v2` and
  `mt19937_64`
- [string](../core/string/README.md): the immutable object shared by a word that `big_integer` follows
- [mdslice](../core/mdslice/README.md): the 2-D view every function of linear algebra takes
- [txt::format](../txt/format.md): the formatting of the numbers
- [The modules](../README.md)
