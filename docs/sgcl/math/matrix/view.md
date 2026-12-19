[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::view, operator mdslice

```cpp
mdslice<double, 2> view() noexcept;                    // (1)
mdslice<const double, 2> view() const noexcept;        // (2)
operator mdslice<const double, 2>() const noexcept;    // (3)
```

The matrix as an [mdslice](../../core/mdslice/README.md) of `rows()` × `columns()`, row-major, over the matrix's own
elements: nothing copied. The view holds the elements as a [slice](../../core/slice/README.md) holds its vector's, so
it stays valid while it lives, whatever happens to the matrix afterwards; while the matrix holds the same elements,
what is written through one is seen through the other.

1. A view to write through.
2. A view to read.
3. The conversion every function of `linalg.h` takes a matrix by: a matrix is passed where an
   `mdslice<const double, 2>` is wanted.

- (1–3) A view's `transposed()` and `sub()` are views too, so a function given `a.view().transposed()` works on Aᵀ
  and one given a block works on the block, with nothing copied.

## Parameters

None.

## Return value

The view.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <utility>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2, 3}, {4, 5, 6}};
    mdslice<double, 2> v = a.view();
    v(0, 0) = 10;
    println("{}", a(0, 0));
    math::matrix ata = a.view().transposed() * a;  // AᵀA, 3 × 3
    println("{}", ata.to_string());
    auto block = a.view().sub(std::pair{0, 2}, std::pair{1, 3});  // columns 1 and 2
    println("{}", math::matrix(block).to_string());
}
```

Output:

```text
10
[[116, 40, 54], [40, 29, 36], [54, 36, 45]]
[[2, 3], [5, 6]]
```

## See also

- [mdslice](../../core/mdslice/README.md): `transposed`, `sub`, `row`
- [data](data.md): the elements as an array
- [matrix](README.md)
