[sgcl](../../README.md) › [math](../README.md) › [error](README.md)

# sgcl::math::error::error

```cpp
constexpr explicit error(errc code) noexcept;    // (1)
error(const error&) noexcept;                    // (2), implicitly declared
```

1. An error of the code with the code's own sentence: what a program's member of a family of the module (a
   factorization of its own) answers where it cannot compute. A value outside the enumerators is kept as it is, its
   sentence `"math: an error of an unknown code"`.
2. A copy: the same code and the same sentence.

The sentences, one a code: `singular` `"math: the matrix is singular"`, `not_positive_definite`
`"math: the matrix is not positive definite"`, `rank_deficient` `"math: the matrix is rank-deficient"`,
`no_convergence` `"math: the iteration did not converge"`, `not_finite`
`"math: a value is not finite (NaN or infinity)"`, `no_sign_change`
`"math: the function has the same sign at both ends of the interval"`, `limit_reached`
`"math: a limit of the options was reached"`, `zero_derivative` `"math: the derivative is zero"`, `infinite_bound`
`"math: a bound is infinite"`. The library's own errors are made with a sentence naming their function; that
constructor is the library's alone. There is no default constructor: an error always has a code.

## Parameters

| Parameter | Description |
|---|---|
| `code` | why, an [errc](../errc.md) |

## Complexity

Constant: nothing is allocated.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::error e(math::errc::not_positive_definite);
    println("{}", e.message());
    constexpr math::error unknown(math::errc(200));
    println("{} {}", unknown.message(), int(unknown.code()));
}
```

Output:

```text
math: the matrix is not positive definite
math: an error of an unknown code 200
```

## See also

- [code](code.md), [message](message.md)
- [sgcl::math::error](README.md)
