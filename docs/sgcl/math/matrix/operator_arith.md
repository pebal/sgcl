[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::operator+=, operator-=, operator\*=, operator/=, sgcl::math::operator\*, operator+, operator-, operator/ (sgcl::math::matrix)

```cpp
namespace sgcl::math {
    class matrix {
        friend matrix operator*(const mdslice<const double, 2>& a,                                   // (1)
                                const mdslice<const double, 2>& b);
        friend vector<double> operator*(const mdslice<const double, 2>& a, span<const double> x);    // (2)
        friend matrix operator*(const mdslice<const double, 2>& a, double s);                        // (3)
        friend matrix operator*(double s, const mdslice<const double, 2>& a);                        // (4)
        friend matrix operator/(const mdslice<const double, 2>& a, double s);                        // (5)
        friend matrix operator+(const mdslice<const double, 2>& a,                                   // (6)
                                const mdslice<const double, 2>& b);
        friend matrix operator-(const mdslice<const double, 2>& a,                                   // (7)
                                const mdslice<const double, 2>& b);
        friend matrix operator-(const mdslice<const double, 2>& a);                                  // (8)

        matrix& operator+=(const mdslice<const double, 2>& b);                                       // (9)
        matrix& operator-=(const mdslice<const double, 2>& b);                                       // (10)
        matrix& operator*=(double s) noexcept;                                                       // (11)
        matrix& operator/=(double s) noexcept;                                                       // (12)
    };
}
```

The arithmetic of matrices. (1–8) take views, so a matrix, a `transposed()` view or a `sub()` block are operands
alike. They are the matrix's hidden friends, found by argument-dependent lookup where a matrix is an operand; an
expression of views alone (`a.view().transposed() * a.view()`) finds the same operators, with the same results and
`noexcept`, through the class of the view ([mdslice](../../core/mdslice/README.md)), which has them only where
`sgcl/math/matrix.h` is included — by `linalg.h`, `optimize.h`, `hypothesis.h` and `math.h`, every header that hands
a program a view of doubles. A unit with core's `mdspan.h` alone has no arithmetic on views.

1. The product A B (`a.columns() == b.rows()`): an `a.rows()` × `b.columns()` matrix.
2. The matrix times a vector, A x (`x.size() == a.columns()`).
3. A s, every element times the scalar.
4. s A.
5. A / s, every element divided by the scalar.
6. A + B, element by element (the shapes equal).
7. A − B.
8. −A.
9. `*this = *this + b`: the sum made as a new matrix and taken.
10. `*this = *this - b`.
11. Every element times `s`, in place.
12. Every element divided by `s`, in place.

## How it works

(1) packs both operands into panels outside the managed heap and runs a register-blocked kernel over them (NEON
fused multiply-adds on arm64); from 2^21 multiply-adds the work is split over the scheduler's workers, the calling
thread taking part, and each element's sum is taken in the same order whatever the split, so the result has the same
bits on one thread and on many. The panels take at most 512 KB of B and 192 KB of A a worker (or the slice of A whole,
at most 6 MB, when it is split over fewer than 32 blocks of 96 rows), freed on return; below 4096 multiply-adds it is
plain loops and nothing is packed ([README](README.md#how-it-works)). (2) is a dot product per row for row-major data
and a sum of scaled columns for column-major data, allocating only the result. The others are one pass, making one
new matrix ((9) and (10) too, the old elements left to the collector); (11) and (12) allocate nothing.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the operands, any 2-D views of doubles |
| `x` | the vector |
| `s` | the scalar |

## Return value

- (1), (3–8) The new matrix.
- (2) The vector of `a.rows()` values.
- (9–12) `*this`.

## Complexity

- (1) 2mkn floating-point operations for an m × k times a k × n matrix.
- (2) 2mn.
- (3–12) Linear in the elements.

## Exceptions

- (1), (2), (6), (7), (9), (10) `invalid_argument`, naming the shapes, when they do not fit together; the operands
  are left as they were.
- (11–12) None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2}, {3, 4}};
    math::matrix b = {{0, 1}, {1, 0}};
    println("{}", (a * b).to_string());
    println("{}", (a.view().transposed() * a).to_string());
    println("{}", (2 * a - b / 2).to_string());
    vector<double> x = {1, 1};
    println("{}", a * x);
    a += b;
    a *= 10;
    println("{}", a.to_string());
}
```

Output:

```text
[[2, 1], [4, 3]]
[[10, 14], [14, 20]]
[[2, 3.5], [5.5, 8]]
[3, 7]
[[10, 30], [40, 40]]
```

## See also

- [dot](../dot.md): the product of two vectors
- [operator==](operator_cmp.md)
- [matrix](README.md)
