[sgcl](../README.md) › [math](README.md)

# sgcl::math::digamma

```cpp
double digamma(double x) noexcept;
```

The digamma function ψ(x) = Γ′(x) / Γ(x), the derivative of ln Γ: in the maximum likelihood of the gamma and beta
distributions and the expectations of a Dirichlet. NaN at the poles 0, −1, −2, …, at −infinity and for NaN; +infinity
at +infinity. Within 8 ulp for x > 0, within 1e-14 · max(1, |ψ|) absolute below 0 (against mpmath). scipy's
`digamma`. The header is `sgcl/math/special.h`.

## How it works

For x > 0 the recurrence ψ(x) = ψ(x + 1) − 1/x up to 10 and the asymptotic series there; near its positive zero
(x ≈ 1.4616) a Taylor series about the zero, so the small values keep their relative precision. Below 0 the
reflection ψ(x) = ψ(1 − x) − π / tan(πx), the tangent taken of the distance to the nearest integer. No allocation.

## Parameters

| Parameter | Description |
|---|---|
| `x` | the argument |

## Return value

ψ(x).

## Complexity

Constant: at most 10 steps of the recurrence.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{:.15f}", math::digamma(1));      // -γ, Euler's constant
    println("{:.15f}", math::digamma(0.5));
    println("{:.15f}", math::digamma(-0.5));
    println("{}", math::digamma(-2));
}
```

Output:

```text
-0.577215664901532
-1.963510026021423
0.036489973978577
nan
```

## See also

- [log_beta](log_beta.md)
- [README: math](README.md)
