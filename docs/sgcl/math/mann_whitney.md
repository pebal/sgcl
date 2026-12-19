[sgcl](../README.md) › [math](README.md)

# sgcl::math::mann_whitney

```cpp
test_result mann_whitney(span<const double> a, span<const double> b,
                         alternative h = alternative::two_sided);
```

The Mann–Whitney U test (Wilcoxon's rank-sum test), scipy's `mannwhitneyu`: whether the values of one sample tend to
be larger than the other's, by ranks alone and without assuming a distribution. U is the number of pairs (x of a, y
of b) with x > y, a tie counting ½: the statistic of a. Without ties and with neither sample above 30 values the
p-value is exact; otherwise it is the normal approximation with the correction for ties and a continuity correction
of ½. An empty sample, a NaN, or samples whose values are all one tie give NaN; `df` is 0. The header is
`sgcl/math/hypothesis.h`.

## How it works

The two samples are pooled into one vector (16 bytes a value) and sorted, and the ranks of a summed with the average
rank given to each tie. The exact distribution of U comes from the recurrence over the sizes, (n_a + 1)(n_a n_b + 1)
doubles twice and O(n_a · n_b · n_a n_b) work, which the limit of 30 keeps below a few million operations.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the samples |
| `h` | the [alternative](alternative.md): `greater` when a is expected larger |

## Return value

The [test_result](test_result.md): U of a and the p-value.

## Complexity

O((n_a + n_b) log(n_a + n_b)), and the exact distribution's O(n_a² n_b²) when it is used.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    vector<double> old_build = {12.1, 13.4, 11.8, 12.9, 14.2, 13.1, 12.5};
    vector<double> new_build = {10.9, 11.5, 12.0, 10.4, 11.1, 11.9};
    auto r = math::mann_whitney(old_build, new_build, math::alternative::greater);
    println("U = {}, p = {:.6f}", r.statistic, r.p_value);
}
```

Output:

```text
U = 40, p = 0.002331
```

## See also

- [t_test](t_test.md): the means of normal samples
- [ks_test](ks_test.md)
- [README: math](README.md)
