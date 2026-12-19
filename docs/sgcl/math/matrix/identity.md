[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::identity

```cpp
static matrix identity(size_t n);
```

The identity matrix of n rows and n columns: ones on the diagonal, zeros elsewhere.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the rows and the columns |

## Return value

The matrix.

## Complexity

Linear in n².

## Exceptions

- `length_error` when n × n × 8 bytes does not fit in `size_t`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{2, 1}, {1, 3}};
    println("{}", math::matrix::identity(3).to_string());
    println("{}", a * math::matrix::identity(2) == a);
}
```

Output:

```text
[[1, 0, 0], [0, 1, 0], [0, 0, 1]]
true
```

## See also

- [(constructor)](matrix.md)
- [matrix](README.md)
