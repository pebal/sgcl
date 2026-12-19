[sgcl](../README.md) › [math](README.md)

# sgcl::math::chi_squared_independence

```cpp
test_result chi_squared_independence(const mdslice<const double, 2>& table);
```

Pearson's χ² test of the independence of the rows and the columns of a contingency table, scipy's
`chi2_contingency(correction=False)`: the expected count of a cell is its row's total times its column's over the
whole, χ² = Σ (o − e)² / e, with (r − 1)(c − 1) degrees of freedom. No continuity correction is applied, for a 2 × 2
table either. A table without two rows and two columns gives NaN. The header is `sgcl/math/hypothesis.h`.

## How it works

Two passes over the table: the row and the column totals (r + c doubles), then the sum. Any view works, a
[matrix](matrix/README.md) or a block of one.

## Parameters

| Parameter | Description |
|---|---|
| `table` | the counts, rows by columns |

## Return value

The [test_result](test_result.md): χ², the p-value and (r − 1)(c − 1).

## Complexity

Linear in the cells.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // preference of three products by two groups
    math::matrix table = {{30, 45, 25}, {50, 35, 15}};
    auto r = math::chi_squared_independence(table);
    println("chi2 = {:.4f}, p = {:.6f}, df = {}", r.statistic, r.p_value, r.df);
}
```

Output:

```text
chi2 = 8.7500, p = 0.012588, df = 2
```

## See also

- [chi_squared_test](chi_squared_test.md)
- [README: math](README.md)
