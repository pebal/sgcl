[sgcl](../../../README.md) › [math](../../README.md) › [mixin](../README.md)

# sgcl::math::mixin::mat\<D\>

```cpp
#include <sgcl/math/mixin/mat.h>   // or <sgcl/math.h>

namespace sgcl::math::mixin {
    template<class D>
    class mat;
}
```

`sgcl::math::mixin::mat<D>` is the provider of [family::mat](../../family/mat.md), the part of a small matrix of
floats, column-major as a GPU takes it, that is the same at every size: [identity](identity.md) and [data](data.md),
the floats column after column, over what the class gives itself, its `columns` and a default constructor that makes
the identity. [mat3](../../mat3.md) and [mat4](../../mat4.md) derive it. Each declares the family in its own
`families` line, and [the family's page](../../family/mat.md) says how a function takes a `mat3` and a `mat4` alike;
the provider declares nothing.

A flat CRTP base, as the [mixins of core](../../../core/mixin/README.md) are: no virtual method, no state. The
element `operator()`, `transposed`, `determinant`, `inverse` and the products follow the size and stay with the
classes.

## Rules

- **What the class gives**, by name: `columns`, an array of its vectors of floats, the identity by default, and a
  default constructor that makes it; `data()` is the address of the first float of the first column. The class
  declares [family::mat](../../family/mat.md) in its own line, with its `*` and `transposed`, which the family asks
  for and the provider does not read.
- **An empty base.** The class keeps its size, its layout and its own copy. The provider's default constructor is
  public, its copy constructor and assignment protected: it is copied only with its class, never taken by value apart
  from it.
- **It compares only itself.** The provider holds nothing; its `==` and `<=>` are templates chosen only for two
  provider subobjects of one class, what the class's defaulted `==` and `<=>` ask of their base, and answer equal.
  So the classes' own `==` is their numbers', and a matrix compared with the provider, `mat3() == mixin::mat<mat3>()`,
  does not compile, nor does `mat3 == mat4`.
- **Not the dense matrix.** [matrix](../../matrix/README.md) is not of the family: doubles, row-major, of any shape,
  its `*=` by a number where `mat3` and `mat4` multiply matrices.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: a matrix keeps its size and layout (`mat4` sixty-four bytes, the sixteen floats with no gap), and
stays trivially copyable and of standard layout. The methods are inline in the header, with no virtual call and no
allocation; they compile to the code the classes' own bodies did.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The matrix that derives the provider and names itself as the argument (`struct mat4 : public mixin::mat<mat4>`). It declares [family::mat](../../family/mat.md) in its own line and gives `columns`, an array of its vectors of floats, and a default constructor that makes the identity. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |
| [identity](identity.md) | the identity matrix (static) |
| [data](data.md) | the floats, column after column |

## Non-member functions

| Function | Description |
|---|---|
| `operator==`, `operator<=>` | of two provider subobjects of one class, equal: what a class's defaulted comparison asks of its base |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

// A matrix of the program: two columns of vec2, the identity by default;
// identity and data come from the provider
struct mat2 : math::mixin::mat<mat2> {
    using families = sgcl::families<math::family::mat>;

    math::vec2 columns[2] = {{1, 0}, {0, 1}};

    mat2() = default;
    mat2(math::vec2 a, math::vec2 b) : columns{a, b} {}

    mat2 operator*(const mat2& m) const {
        return {apply(m.columns[0]), apply(m.columns[1])};
    }

    mat2 transposed() const {
        return {{columns[0].x, columns[1].x}, {columns[0].y, columns[1].y}};
    }

    bool operator==(const mat2& m) const {
        return columns[0] == m.columns[0] && columns[1] == m.columns[1];
    }

private:
    math::vec2 apply(math::vec2 v) const {
        return columns[0] * v.x + columns[1] * v.y;
    }
};

int main() {
    mat2 scale({2, 0}, {0, 3});
    const float* f = scale.data();
    println("{} {} {} {}", f[0], f[1], f[2], f[3]);
    println("{} {}", scale * mat2::identity() == scale, scale.transposed() == scale);
}
```

Output:

```text
2 0 0 3
true true
```

## See also

- [family::mat](../../family/mat.md): the contract, and what a function asks for to take any of these matrices
- [mat3](../../mat3.md), [mat4](../../mat4.md): the matrices that derive it
- [req::declares](../../../core/req/declares.md): the concept that asks for a family
- [the mixins of math](../README.md)
