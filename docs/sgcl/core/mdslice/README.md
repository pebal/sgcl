[sgcl](../../README.md) › [core](../README.md)

# sgcl::mdslice\<T, Rank\>

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T, size_t Rank = 2>
    class mdslice;
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::mdslice<T, Rank>` is the library's own: the elements of a [slice](../slice/README.md) seen as a
`Rank`-dimensional array, row-major by default or with strides of one's own. It holds the slice, and so the slice's
owner — a vector's buffer, an image's pixels stay alive while the mdslice lives — so it may be returned from a
function, kept in a managed object and passed to the library's compiled functions, which take it where a
`std::mdspan` (a view of nothing it holds) could not be kept. It is indexed `m(i, j)` in any standard, `m[i, j]` in
C++23; its parts, rows and its transposition share the elements and the owner. [view()](view.md) gives the same
elements as an `mdspan` for code written for the standard's.

## Rules

- A copy shares the elements and the owner; nothing is ever copied by the mdslice.
- What the shape reaches is checked once, when it is made (an overflow of the extents' product included); an
  access is then the strides' arithmetic, unchecked in a release build.
- Thread safety is that of the elements: concurrent readers, or one writer, with the program's own synchronization.
- No arithmetic of its own. The operators of views of doubles (`a * b`, `a + b`, `a * 2`, `-a`) are math's, there
  for a view wherever `sgcl/math/matrix.h` is included, as `linalg.h`, `optimize.h`, `hypothesis.h` and `math.h` do
  ([the operators of math](../../math/matrix/operator_arith.md)); a unit with this header alone has none.

## How it works

It is the slice (three words: the owner, the first element, the end), the `Rank` extents and the `Rank` strides in
elements: 56 bytes for rank 2, its layout fixed. An element is `elements()[sum(i_r * stride_r)]`, inline; nothing is
allocated by the view or by its parts. Choose it over [mdspan](../mdspan/README.md) when the view must keep its
elements alive or cross into the compiled library; choose `mdspan` for static extents and layouts of the
standard's.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the elements, `const` for a view that only reads. |
| `Rank` | The number of dimensions, at least 1; 2 by default. |

## Member types

| Type | Definition |
|---|---|
| `element_type` | `T` |
| `value_type` | `std::remove_cv_t<T>` |
| `size_type` | `size_t` |
| `reference` | `T&` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](mdslice.md) | the elements of a slice or a container, row-major or with strides |
| `operator=` | copies the view; implicitly declared |

#### Element access

| Function | Description |
|---|---|
| [operator()](operator_call.md) | the element at the indices |
| [operator[]](operator_at.md) | the same, C++23's form |
| [at](at.md) | the element at the indices, checked |
| [elements](elements.md) | the slice, its owner included |

#### Observers

| Function | Description |
|---|---|
| [rank](rank.md) | the number of dimensions |
| [extent](extent.md) | the extent of a dimension |
| [stride](stride.md) | the step along a dimension |
| [size](size.md) | the number of elements |
| [empty](empty.md) | checks whether an extent is 0 |
| [contiguous](contiguous.md) | checks whether the elements are row-major without gaps |

#### Views

| Function | Description |
|---|---|
| [sub](sub.md) | a part, the rank kept |
| [row](row.md) | a row, one dimension less |
| [transposed](transposed.md) | the rows and the columns swapped |
| [view](view.md) | the elements as an `mdspan` |
| [operator mdslice\<const T, Rank\>](operator_conv.md) | the same view over `const T` |

## Complexity

An access: constant. Making a view, a part or a row: linear in `Rank`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>

using namespace sgcl;

// A grid made here and returned: the mdslice keeps its buffer
mdslice<double> grid(size_t rows, size_t columns) {
    vector<double> cells(rows * columns);
    for (size_t i = 0; i < cells.size(); ++i) {
        cells[i] = double(i);
    }
    return mdslice<double>(cells, {rows, columns});
}

int main() {
    mdslice<double> g = grid(3, 4);
    println("{} {}", g(2, 3), g.transposed()(3, 2));
    auto middle = g.sub(std::pair{1, 3}, std::pair{1, 3});
    println("{}x{} {} {}", middle.extent(0), middle.extent(1), middle(0, 0), middle(1, 1));
    println("{}", g.row(1).elements());
}
```

Output:

```text
11 11
2x2 5 10
[4, 5, 6, 7]
```

## See also

- [mdspan](../mdspan/README.md): the standard's view, which holds nothing
- [slice](../slice/README.md): the elements it views
- [README: Classes](../README.md#classes)
