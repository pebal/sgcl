[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::operator==, operator!= (sgcl::math::matrix)

```cpp
friend bool operator==(const matrix& a, const matrix& b) noexcept;
```

Whether the two matrices have the same shape and equal elements, as doubles compare: a NaN is equal to nothing, so a
matrix holding one is not equal to itself, and 0 and −0 are equal. `!=` is its negation, written by the compiler. A
test of nearness is a [norm](../norm.md) of the difference.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the matrices |

## Return value

`true` when the shapes and every element are equal.

## Complexity

Linear in the elements; constant when the shapes differ.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2}, {3, 4}};
    math::matrix b = a;
    println("{} {}", a == b, a == a.transposed());
    b(0, 0) = std::nan("");
    println("{}", b == b);
    println("{}", math::matrix(2, 3) != math::matrix(3, 2));
}
```

Output:

```text
true false
false
true
```

## See also

- [norm](../norm.md): `norm(a - b)` for a nearness
- [matrix](README.md)
