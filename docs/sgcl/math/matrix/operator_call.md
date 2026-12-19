[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::operator()

```cpp
double& operator()(size_t i, size_t j) noexcept;         // (1)
double operator()(size_t i, size_t j) const noexcept;    // (2)
```

The element of row `i` and column `j`, `data()[i * columns() + j]`.

1. The element, to read or write.
2. Its value.

- (1–2) Unchecked in Release, as a pointer's index is; an index past the shape stops a Debug build at an assertion.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the row, below `rows()` |
| `j` | the column, below `columns()` |

## Return value

1. A reference to the element.
2. The element.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a(3, 3);
    for (int i : range(3)) {
        for (int j : range(3)) {
            a(i, j) = 10 * i + j;
        }
    }
    println("{}", a.to_string());
    println("{}", a(2, 1));
}
```

Output:

```text
[[0, 1, 2], [10, 11, 12], [20, 21, 22]]
21
```

## See also

- [data](data.md): the elements as an array
- [matrix](README.md)
