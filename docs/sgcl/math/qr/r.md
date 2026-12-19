[sgcl](../../README.md) › [math](../README.md) › [qr](README.md)

# sgcl::math::qr::r

```cpp
matrix r() const;
```

R, k × n with k = min(m, n), upper triangular (zeros below the diagonal): A P = Q R. Its diagonal may be negative;
with pivoting its magnitudes do not grow down the diagonal. A new matrix each call.

## Parameters

None.

## Return value

R.

## Complexity

Linear in its elements.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::qr f(math::matrix{{3, 1}, {4, 2}});
    println("{}", f.r().to_string());
}
```

Output:

```text
[[-5, -2.2], [0, 0.3999999999999999]]
```

## See also

- [q](q.md)
- [rank](rank.md): R's diagonal above a tolerance
- [qr](README.md)
