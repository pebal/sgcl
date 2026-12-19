[sgcl](../../README.md) › [math](../README.md) › [family](README.md)

# sgcl::math::family::eigen_decomposition

```cpp
#include <sgcl/math/family.h>   // or <sgcl/math.h>

namespace sgcl::math::family {
    struct eigen_decomposition;  // ok() -> bool, values(), vectors(), each const
}
```

The family of the eigenproblems of a square matrix, solved once by the constructor: whatever says whether its
iteration converged and gives the eigenvalues and the eigenvectors it found, and declares the family in one line.
Its members are [eigen](../eigen/README.md), of a general matrix, and
[eigen_symmetric](../eigen_symmetric/README.md), of a symmetric one. It is what numpy's `linalg.eig` and
`linalg.eigh` both answer, asked for statically. The family is static: a function over it takes the full class and
calls its operations through its own type.

## Contract

What a function over `const req::declares<math::family::eigen_decomposition> auto&` may call; each member is
`const`.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `ok()` | `ok() const`, exactly `bool` | whether the iteration converged to finite results; false for NaN or infinity | required | constant |
| `values()` | `values() const`, of the class's own type | the eigenvalues: complex, in the order of the Schur form, of `eigen`; real and ascending of `eigen_symmetric` | required | constant: kept since the constructor |
| `vectors()` | `vectors() const`, of the class's own type | the eigenvectors, column `j` that of `values()[j]`; empty when the object was made without them | required | constant: kept since the constructor |

The contract asks for no `noexcept`; every member of the library declares the three `noexcept`.

The types of the results differ, `vector<complex<double>>` and a view of complex numbers beside `vector<double>`
and a `matrix`, so a function over the family reads them as the class gives them: `size()` of the values, the
element of a vector by its row and its column.

## Implications

`eigen_decomposition` implies nothing and is implied by nothing.

## Provider

None. The results differ in type, and each member computes them in the library.

## Value

None. Nothing in the library keeps a decomposition whose kind it does not know.

## The form of a function

- A function over either decomposition takes the full class,
  `const req::declares<math::family::eigen_decomposition> auto& e`, and calls `e.ok()` and `e.values()`: the class's
  own runs, a static call, and nothing is made at the call. A task takes it by value, a copy of the handle, which
  shares the decomposition.
- A test checks membership with `static_assert(req::declares<T, math::family::eigen_decomposition>)`, and its
  negation for a type outside the family: [svd](../svd/README.md), a class of the program with the members and no
  line.

## A class of the program

A class joins by the line, `using families = sgcl::families<math::family::eigen_decomposition>;`, and the three
members of the contract's shape; every function of the form above takes it then.

## Satisfied by

- [eigen](../eigen/README.md), [eigen_symmetric](../eigen_symmetric/README.md);
- a class derived from one of them, which finds its line;
- a class with the line and the three members.

Not by [svd](../svd/README.md), whose singular values are not eigenvalues, a
[factorization](factorization.md); nor by a class with the members and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

// Either decomposition: how many eigenvalues it found
size_t count_values(const req::declares<math::family::eigen_decomposition> auto& e) {
    return e.ok() ? e.values().size() : 0;
}

int main() {
    math::matrix a = {{2, 1}, {1, 2}};
    println("{} {}", count_values(math::eigen_symmetric(a)), count_values(math::eigen(a)));
    println("{} {}", req::declares<math::eigen, math::family::eigen_decomposition>,
            req::declares<math::svd, math::family::eigen_decomposition>);
}
```

Output:

```text
2 2
true false
```

## See also

- [The families of math](README.md)
- [eigen](../eigen/README.md), [eigen_symmetric](../eigen_symmetric/README.md): the members
- [factorization](factorization.md): the factorizations, the SVD among them
- [req::declares](../../core/req/declares.md)
