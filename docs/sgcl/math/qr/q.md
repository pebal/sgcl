[sgcl](../../README.md) › [math](../README.md) › [qr](README.md)

# sgcl::math::qr::q

```cpp
matrix q() const;
```

Q of the thin form, m × k with k = min(m, n): orthonormal columns, A P = Q R. Formed on each call by applying the
kept reflections, last first, to the first k columns of the identity. A least-squares solve does not need it:
[solve](solve.md) applies the reflections to b directly.

## Parameters

None.

## Return value

Q, a new matrix.

## Complexity

O(mk²) floating-point operations.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::qr f(math::matrix{{3, 1}, {4, 2}, {0, 5}});
    math::matrix q = f.q();
    println("{} x {}", q.rows(), q.columns());
    math::matrix qtq = q.view().transposed() * q;
    println("{:.12f} {:.12f}", qtq(0, 0), qtq(0, 1));
}
```

Output:

```text
3 x 2
1.000000000000 -0.000000000000
```

## See also

- [r](r.md)
- [qr](README.md)
