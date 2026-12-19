[sgcl](../README.md) › [math](README.md)

# sgcl::math::dot

```cpp
double dot(span<const double> a, span<const double> b);
```

The dot product Σ aᵢ bᵢ of two vectors of one length; 0 for empty ones. The header is `sgcl/math/linalg.h`.

## How it works

One pass over both, on NEON in four independent chains of fused multiply-adds on arm64, the chains summed at the
end: the order of the additions is not left to right, so the result may differ from a plain loop's in
the last bits, by at most about n · ε · Σ|aᵢ bᵢ|, as any summation's. No allocation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the vectors, of one length |

## Return value

The sum of the products.

## Complexity

Linear in the length.

## Exceptions

- `invalid_argument` when the lengths differ.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    vector<double> a = {1, 2, 3};
    vector<double> b = {4, -5, 6};
    println("{}", math::dot(a, b));
}
```

Output:

```text
12
```

## See also

- [norm](norm.md)
- [operator\*](matrix/operator_arith.md): a matrix times a vector
- [README: math](README.md)
