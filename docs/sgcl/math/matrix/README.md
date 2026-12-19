[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::matrix

```cpp
#include <sgcl/math/matrix.h>   // or <sgcl/math/linalg.h>, <sgcl/math.h>

namespace sgcl::math {
    class matrix;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::matrix` is a dense matrix of doubles that owns its elements, row after row in one block: the value the
functions of linear algebra take and give. It is a value as a [vector](../../core/vector/README.md) is — a copy copies
the elements — where numpy's `ndarray` shares them between views and gonum's `mat.Dense` is a pointer; the sharing
is what [view](view.md) gives on request. The matrix and its operators are declared in `matrix.h`, the
factorizations and solvers in `linalg.h`, which includes it. Every function of `linalg.h` takes its matrices as
`mdslice<const double, 2>` ([mdslice](../../core/mdslice/README.md)): a matrix converts to one, and so does any 2-D view
with strides — a `transposed()` view, a `sub()` block, a matrix of another program's memory — with nothing copied. Go's
standard library has no matrix.

## Rules

- **A value.** A copy copies rows × columns × 8 bytes; a move moves the handle. `a == b` compares the shapes and the
  elements as doubles compare (NaN equal to nothing).
- **Row-major.** Element (i, j) is `data()[i * columns() + j]`, the rows contiguous, as C and numpy lay them out.
- **Shapes are the program's.** Shapes that do not fit together (a product of 2 × 3 and 2 × 3, a sum of different
  shapes) throw `invalid_argument` naming them, checked once per call; rows × columns × 8 bytes past `size_t` throws
  `length_error` before anything is allocated. `operator()` is unchecked in Release and asserted in Debug.
- **What the numbers decide is not an error.** NaN and infinity go through the arithmetic as through a double's.
- **A text form.** `to_string` writes `"[[1, 2], [3, 4]]"`, each number the shortest text that reads back as it;
  [parse](parse.md) reads it back bit for bit, and the constructor from a string is for a literal of the program.
- **The operators take views.** They are the matrix's hidden friends, found by argument-dependent lookup for an
  expression with a matrix; an expression of views alone (`a.view().transposed() * a`, two `sub()` blocks) finds the
  same operators through the view's class. They are declared in `matrix.h` with the matrix, and every header that
  hands a program a view of doubles includes it (`linalg.h`, `optimize.h`, `hypothesis.h`, `math.h`): a unit that
  includes core's `mdspan.h` alone has no arithmetic on views. Nothing of them is named in `sgcl`.

## How it works

A matrix is 40 bytes: the [vector](../../core/vector/README.md) of its elements on the managed heap and the two
extents. Element-wise operations (`+`, `-`, a scalar's `*` and `/`, `transposed`) make one new matrix in one pass;
`+=` and `-=` make the sum or the difference as a new matrix and take it, the old elements left to the collector,
while `*=` and `/=` by a scalar write in place.

The product of two matrices packs the operands into panels outside the managed heap and multiplies them by a block
of 6 × 8 elements kept in registers (fused multiply-adds by lane on NEON on arm64, the same loops in plain C++
elsewhere): B 256 rows × 256 columns at a time (at most 512 KB), A 96 rows × 256 at a time (192 KB). Below 4096
multiply-adds it is three plain loops, nothing packed. From 2^21 multiply-adds (128³) the work is split over the
scheduler's workers by blocks of rows and runs of columns, the calling thread taking part (with every worker busy it
does all of it itself); split over 32 blocks of rows or more each worker packs its own block of A (192 KB a worker
whatever the rows), split over fewer the slice of A is packed whole (at most 31 blocks, 6 MB). The panels are freed
on return. Each element's sum is taken in the same order whatever the split, so a product gives the same bits on one
thread and on twenty. A matrix times a vector is a dot product per row for row-major data (NEON, four chains of
fused multiply-adds), a scaled sum of the columns for column-major data (a `transposed()` view), and plain loops for
other strides: no packing, no allocation but the result.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](matrix.md) | 0 × 0, a shape filled with a value, rows in braces, a copy of a view, a literal |
| `(destructor)` | drops the handle; the elements are left to the collector |
| [identity](identity.md) | n × n, ones on the diagonal |
| [parse](parse.md) | a matrix from its text, or the [parse_error](../parse_error/README.md) |

#### Element access

| Function | Description |
|---|---|
| [operator()](operator_call.md) | the element of row i and column j |
| [data](data.md) | the elements, row after row |

#### Capacity

| Function | Description |
|---|---|
| [rows](rows.md) | the number of rows |
| [columns](columns.md) | the number of columns |
| [size](size.md) | rows × columns |
| [empty](empty.md) | whether it has no elements |

#### Views

| Function | Description |
|---|---|
| [view, operator mdslice](view.md) | the matrix as an `mdslice` that holds its elements |

#### Operations

| Function | Description |
|---|---|
| [transposed](transposed.md) | a new matrix of the columns as rows |
| [operator+=, operator-=, operator\*=, operator/=](operator_arith.md) | the sum or the difference with a view, the product or the quotient by a scalar |
| [to_string](to_string.md) | `"[[1, 2], [3, 4]]"`, reading back bit for bit |

## Non-member functions

| Function | Description |
|---|---|
| [operator\*, operator+, operator-, operator/](operator_arith.md) | the products of matrices and vectors, the sum, the difference, the scalings |
| [operator==](operator_cmp.md) | the same shape and the same elements |

## Complexity

Element access and the extents in constant time. A copy, `transposed`, the element-wise operations, `to_string` and
`parse` are linear in the elements. The product of an m × k and a k × n matrix takes 2mkn floating-point operations,
a matrix times a vector 2mn.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2}, {3, 4}};
    math::matrix b = math::matrix::identity(2) * 10;
    math::matrix c = a * b + a;
    println("{}", c.to_string());
    println("{} x {}, c(1, 0) = {}", c.rows(), c.columns(), c(1, 0));
    vector<double> x = {1, -1};
    println("{}", a * x);
}
```

Output:

```text
[[11, 22], [33, 44]]
2 x 2, c(1, 0) = 33
[-1, -1]
```

## See also

- [lu](../lu/README.md), [cholesky](../cholesky/README.md), [qr](../qr/README.md), [svd](../svd/README.md),
  [eigen_symmetric](../eigen_symmetric/README.md), [eigen](../eigen/README.md): the factorizations of a matrix
- [solve](../solve.md), [least_squares](../least_squares.md), [inverse](../inverse.md),
  [determinant](../determinant.md), [rank](../rank.md): their one-line forms
- [dot](../dot.md), [norm](../norm.md): products and norms of vectors and matrices
- [mdslice](../../core/mdslice/README.md): the view every function takes
- [mat3](../mat3.md), [mat4](../mat4.md): the small matrices of floats of a 3D scene
- [README: math](../README.md)
