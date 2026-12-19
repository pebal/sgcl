[sgcl](../../README.md) › [math](../README.md) › [cholesky](README.md)

# sgcl::math::cholesky::ok

```cpp
bool ok() const noexcept;
```

Whether A is positive definite: every pivot came out above zero. A NaN pivot is not above zero, so a matrix holding
a NaN in its lower triangle is not ok. A positive semidefinite matrix (a zero eigenvalue) is not ok either, or it is
by the rounding of its last pivot: the test is of the numbers as computed.

## Parameters

None.

## Return value

`true` when the factorization completed.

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
    math::matrix definite = {{2, 1}, {1, 2}};
    math::matrix indefinite = {{1, 2}, {2, 1}};
    println("{} {}", math::cholesky(definite).ok(), math::cholesky(indefinite).ok());
}
```

Output:

```text
true false
```

## See also

- [l](l.md): what is factored when it is not ok
- [cholesky](README.md)
