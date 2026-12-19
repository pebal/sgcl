[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::matrix

```cpp
matrix() noexcept = default;                                          // (1)
matrix(size_t rows, size_t columns, double fill = 0.0);               // (2)
matrix(std::initializer_list<std::initializer_list<double>> rows);    // (3)
explicit matrix(const mdslice<const double, 2>& m);                   // (4)
explicit matrix(string_view text);                                    // (5)
matrix(std::nullptr_t) = delete;                                      // (6)
matrix(const matrix& other);                                          // (7), implicitly declared
matrix(matrix&& other) noexcept;                                      // (8), implicitly declared
```

Makes a matrix.

1. 0 × 0, no elements.
2. `rows` × `columns`, every element `fill`.
3. Its rows in braces, `{{1, 2}, {3, 4}}`: as many rows as the outer braces hold, each of the same length. `{}` is
   0 × 0.
4. A copy of the elements of a view, whatever its strides: a `transposed()` view becomes a transposed matrix, a
   `sub()` block a matrix of the block.
5. The matrix a literal of the program writes, `math::matrix("[[1, 2], [3, 4]]")`: [parse](parse.md)'s value. A text
   from outside is parsed instead, where a mistake is an answer and not an exception.
6. Deleted: `matrix(nullptr)` and `matrix(0)` do not compile; a null pointer, which a literal `0` also is, would
   otherwise reach the text's view.
7. A copy of the elements.
8. Takes the elements of `other`, which is left 0 × 0.

## Parameters

| Parameter | Description |
|---|---|
| `rows`, `columns` | the shape |
| `fill` | the value of every element |
| `rows` (3) | the rows, each a list of the same length |
| `m` | the view copied |
| `text` | the text, as [to_string](to_string.md) writes it |
| `other` | the matrix copied or moved from |

## Complexity

- (1), (8) Constant.
- (2–5), (7) Linear in the elements.

## Exceptions

- (2) `length_error` when rows × columns × 8 bytes does not fit in `size_t`, before anything is allocated.
- (3) `invalid_argument` when the rows are not of one length.
- (5) `bad_expected_access<parse_error>` with [parse](parse.md)'s message when the text is not a matrix.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix zeros(2, 3);
    math::matrix twos(2, 2, 2.0);
    math::matrix a = {{1, 2, 3}, {4, 5, 6}};
    math::matrix t(a.view().transposed());
    math::matrix b("[[1.5, -2], [0, 1e10]]");
    println("{}", zeros.to_string());
    println("{}", twos.to_string());
    println("{}", t.to_string());
    println("{}", b.to_string());
}
```

Output:

```text
[[0, 0, 0], [0, 0, 0]]
[[2, 2], [2, 2]]
[[1, 4], [2, 5], [3, 6]]
[[1.5, -2], [0, 1e+10]]
```

## See also

- [identity](identity.md): n × n, ones on the diagonal
- [parse](parse.md): a text from outside
- [matrix](README.md)
