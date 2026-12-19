[sgcl](../README.md) › [math](README.md)

# sgcl::math::chi_squared_test

```cpp
test_result chi_squared_test(span<const double> observed, span<const double> expected = {});
```

Pearson's χ² test of goodness of fit, scipy's `chisquare`: χ² = Σ (o − e)² / e over the k categories, with k − 1
degrees of freedom, the p-value the [chi_squared](chi_squared.md) distribution's upper tail. Without expected counts
each is the observed total over k (all categories equally likely); expected counts are taken as given, and their
total should be the observed one's. Fewer than two categories give NaN. The header is `sgcl/math/hypothesis.h`.

## How it works

One pass over the counts (two without expected ones: the total first); no allocation.

## Parameters

| Parameter | Description |
|---|---|
| `observed` | the counts seen |
| `expected` | the counts expected, of the same length; empty by default: uniform |

## Return value

The [test_result](test_result.md): χ², the p-value and k − 1.

## Complexity

Linear in the categories.

## Exceptions

- `invalid_argument` when `expected` is given and of another length than `observed`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // a die thrown 600 times
    vector<double> faces = {89, 113, 98, 105, 92, 103};
    auto r = math::chi_squared_test(faces);
    println("chi2 = {:.4f}, p = {:.4f}, df = {}", r.statistic, r.p_value, r.df);
    vector<double> seen = {30, 50, 20};
    vector<double> expected = {25, 50, 25};
    println("{:.4f}", math::chi_squared_test(seen, expected).p_value);
}
```

Output:

```text
chi2 = 3.9200, p = 0.5610, df = 5
0.3679
```

## See also

- [chi_squared_independence](chi_squared_independence.md)
- [chi_squared](chi_squared.md)
- [README: math](README.md)
