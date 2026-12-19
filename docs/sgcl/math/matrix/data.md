[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::data

```cpp
double* data() noexcept;                // (1)
const double* data() const noexcept;    // (2)
```

The elements row after row, `size()` of them: element (i, j) at `i * columns() + j`. The pointer is valid while the
matrix holds the elements, until it is assigned to, moved from or destroyed; a [view](view.md) keeps them alive
instead.

- (1–2) For writing and for reading.

## Parameters

None.

## Return value

A pointer to the first element; for an empty matrix, a pointer not to be read.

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
    math::matrix a = {{1, 2}, {3, 4}};
    double* p = a.data();
    p[3] = 40;
    double sum = 0;
    for (size_t k : range(a.size())) {
        sum += p[k];
    }
    println("{} {}", a.to_string(), sum);
}
```

Output:

```text
[[1, 2], [3, 40]] 46
```

## See also

- [operator()](operator_call.md)
- [view](view.md): the elements as a view that keeps them alive
- [matrix](README.md)
