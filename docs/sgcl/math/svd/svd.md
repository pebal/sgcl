[sgcl](../../README.md) › [math](../README.md) › [svd](README.md)

# sgcl::math::svd::svd

```cpp
explicit svd(const mdslice<const double, 2>& a, bool full = false);
```

Decomposes A = U Σ Vᵀ. Thin (`full` false): U is m × k and V n × k, k = min(m, n), what least squares and the rank
need. Full: U is m × m and V n × n, the columns past k completing orthonormal bases of the two spaces (the null space
of A among V's).

## Parameters

| Parameter | Description |
|---|---|
| `a` | the m × n matrix |
| `full` | U and V square; false by default |

## Complexity

O(mn·min(m, n)) ([README](README.md#complexity)).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2}, {3, 4}, {5, 6}};
    math::svd thin(a);
    math::svd full(a, true);
    println("U {} x {}, V {} x {}", thin.u().rows(), thin.u().columns(), thin.v().rows(),
            thin.v().columns());
    println("U {} x {}, V {} x {}", full.u().rows(), full.u().columns(), full.v().rows(),
            full.v().columns());
}
```

Output:

```text
U 3 x 2, V 2 x 2
U 3 x 3, V 2 x 2
```

## See also

- [u](u.md), [v](v.md)
- [svd](README.md)
