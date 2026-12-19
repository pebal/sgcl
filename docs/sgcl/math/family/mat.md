[sgcl](../../README.md) › [math](../README.md) › [family](README.md)

# sgcl::math::family::mat

```cpp
#include <sgcl/math/family.h>   // or <sgcl/math.h>

namespace sgcl::math::family {
    struct mat;  // public columns; m * m, transposed(), data() -> const float*, static identity()
}
```

The family of the small matrices of floats, column-major as a GPU takes them: whatever holds its columns as an array
of vectors in the public field `columns`, multiplies two, gives its transpose, the address of its floats column
after column and the identity, and declares the family in one line. Its members are [mat3](../mat3.md) and
[mat4](../mat4.md). It is what GLSL's `mat3` and `mat4` share, asked for statically. The family is static: a
function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<math::family::mat> auto&` may call; each member is `const`, `identity`
static.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `columns` | a public array of the class's vectors | the columns, `columns[j]` the j-th; the identity by default | required | constant |
| `a * b` | of two of the class, exactly the class | the product, `a` applied after `b` | required | cubic in the size |
| `transposed()` | `transposed() const`, exactly the class | the rows as columns | required | quadratic in the size |
| `data()` | `data() const`, exactly `const float*` | the first float of the first column; the floats follow column after column, as long as the matrix lives | required | constant |
| `M::identity()` | `static identity()`, exactly the class | the identity, what the default constructor makes | required | quadratic in the size |

The contract asks for no `noexcept`; every member of the library declares each `noexcept`.

The element `m(row, column)`, `determinant`, `inverse`, the product with a vector and the compound assignments are
each class's own and outside the contract: they follow the size, and a function that needs them asks for them
beside the family or takes the classes it knows.

## Implications

`mat` implies nothing and is implied by nothing.

## Provider

[mixin::mat\<D\>](../mixin/mat/README.md) gives a member [identity](../mixin/mat/identity.md) and
[data](../mixin/mat/data.md) over the class's own `columns` and default constructor, inline. Every member derives
it. It looks at no family and declares nothing.

## Value

None. A matrix is multiplied and read per value, and nothing in the library keeps a matrix whose class it does not
know.

## The form of a function

- A function over any small matrix takes the full class, `const req::declares<math::family::mat> auto& m`, and
  calls `m.transposed()` and the other members: the class's own or its provider's run, a static call, and nothing is
  made at the call. Where the arguments and the result are of one class, the parameter is named,
  `template<class M> requires req::declares<M, math::family::mat>`.
- A test checks membership with `static_assert(req::declares<T, math::family::mat>)`, and its negation for a type
  outside the family: [matrix](../matrix/README.md), [affine](../affine.md), a class of the program with the members
  and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<math::family::mat>;`, its `columns`, `*` and
`transposed`, and `data` and `identity` of its own or from [mixin::mat](../mixin/mat/README.md); every function of
the form above takes it then.

## Satisfied by

- [mat3](../mat3.md), [mat4](../mat4.md);
- a class with the line and the five members, with or without the provider.

Not by [matrix](../matrix/README.md), the dense matrix of doubles, row-major and of any shape; nor by
[affine](../affine.md) or [quaternion](../quaternion.md), which convert to a `mat3` or a `mat4`; nor by a class
derived from a member, whose product is of the base's class; nor by a class with the members and no line.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <iterator>

using namespace sgcl;

// Any small matrix: whether its columns are orthonormal, M Mᵀ = I to a tolerance
template<class M>
    requires req::declares<M, math::family::mat>
bool orthonormal(const M& m) {
    M product = m * m.transposed();
    M id = M::identity();
    for (size_t j : range(std::size(m.columns))) {
        if ((product.columns[j] - id.columns[j]).length() > 1e-5f) {
            return false;
        }
    }
    return true;
}

int main() {
    println("{} {}", orthonormal(math::mat4::rotation({0, 0, 1}, 0.5f)),
            orthonormal(math::mat4::scaling({2, 1, 1})));
    println("{}", orthonormal(math::mat3()));
    println("{} {}", req::declares<math::mat3, math::family::mat>,
            req::declares<math::matrix, math::family::mat>);
}
```

Output:

```text
true false
true
true false
```

## See also

- [The families of math](README.md)
- [mixin::mat](../mixin/mat/README.md): the provider, the identity, the floats and the comparison
- [mat3](../mat3.md), [mat4](../mat4.md): the members
- [vec](vec.md): the family of their columns
- [req::declares](../../core/req/declares.md)
