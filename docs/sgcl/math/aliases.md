[sgcl](../README.md) › [math](README.md)

# sgcl::math::complex\<T\>

```cpp
#include <sgcl/math/aliases.h>   // or <sgcl/math.h>

namespace sgcl::math {
    template<class T>
    using complex = std::complex<T>;
}
```

The standard's `std::complex<T>` under the module's name, so that math's public interface names no `std` type, as
core's [aliases](../core/aliases.md) do for the types of every module. Nothing is added and nothing wrapped:
`math::complex<double>` is `std::complex<double>`, with its operators and the functions of `<complex>` (`std::abs`,
`std::arg`, `std::conj`, `std::polar`), and a program may name it either way. Two words of `T`, no pointer inside:
it lives anywhere.

Where the module takes or gives one: the sequences an [fft](fft/README.md) transforms in place
(`span<complex<double>>`, `span<complex<float>>`) and the coefficients of its real transforms, and the eigenvalues
and eigenvectors of a general matrix ([eigen](eigen/README.md): `values()`, `vectors()`).

The header holds the aliases of the standard's types math names and nothing else: [fft.h](fft/README.md) and
[linalg.h](lu/README.md) include it, so a program that uses neither does not pay for `<complex>`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <complex>
#include <type_traits>

using namespace sgcl;

int main() {
    vector<math::complex<double>> x = {1, 0, 0, 0};
    math::fft(4).forward(x);
    println("{} {}", x[1].real(), std::abs(x[2]));
    println("{}", std::is_same_v<math::complex<float>, std::complex<float>>);
}
```

Output:

```text
1 1
true
```

## See also

- [fft](fft/README.md), [eigen](eigen/README.md): where the module takes and gives complex numbers
- [optional\<T\>, pair\<T1, T2\>, tuple\<Ts...\>](../core/aliases.md): core's aliases of the standard's types
- [sgcl::math](README.md)
