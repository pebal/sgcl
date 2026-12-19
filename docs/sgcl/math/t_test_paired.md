[sgcl](../README.md) › [math](README.md)

# sgcl::math::t_test_paired

```cpp
test_result t_test_paired(span<const double> a, span<const double> b,
                          alternative h = alternative::two_sided);
```

The paired t test, scipy's `ttest_rel`: the one-sample [t_test](t_test.md) of the differences a[i] − b[i] against 0,
for measurements of the same subjects before and after. n − 1 degrees of freedom; fewer than two pairs give NaN. The
header is `sgcl/math/hypothesis.h`.

## How it works

The differences are written into one vector (8 bytes a pair), then tested as one sample.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the paired samples, of one length |
| `h` | the [alternative](alternative.md): `less` when a is expected below b |

## Return value

The [test_result](test_result.md).

## Complexity

Linear in the pairs.

## Exceptions

- `invalid_argument` when the samples are of different lengths.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    vector<double> before = {82, 77, 90, 68, 75, 88, 79};
    vector<double> after = {78, 75, 85, 69, 70, 84, 76};
    auto r = math::t_test_paired(before, after);
    println("t = {:.4f}, p = {:.6f}, df = {}", r.statistic, r.p_value, r.df);
}
```

Output:

```text
t = 3.9302, p = 0.007711, df = 6
```

## See also

- [t_test](t_test.md)
- [README: math](README.md)
