[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::columns

```cpp
size_t columns() const noexcept;
```

The number of columns, the length of every row.

## Parameters

None.

## Return value

The columns; 0 for a 0 × 0 matrix and for one of rows without elements (`"[[]]"`, 1 × 0).

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2, 3}};
    println("{} {}", a.rows(), a.columns());
    println("{}", math::matrix("[[]]").columns());
}
```

Output:

```text
1 3
0
```

## See also

- [rows](rows.md)
- [matrix](README.md)
