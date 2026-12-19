[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::transposed

```cpp
matrix transposed() const;
```

A new matrix of `columns()` rows and `rows()` columns, element (j, i) the element (i, j) of this one. Copied in tiles
of 32 × 32, so that both sides stay in the cache. A function that only reads Aᵀ is given `view().transposed()`
instead, which copies nothing.

## Parameters

None.

## Return value

Aᵀ.

## Complexity

Linear in the elements.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2, 3}, {4, 5, 6}};
    println("{}", a.transposed().to_string());
}
```

Output:

```text
[[1, 4], [2, 5], [3, 6]]
```

## See also

- [view](view.md): `view().transposed()`, Aᵀ without a copy
- [matrix](README.md)
