[sgcl](../README.md) › [math](README.md)

# sgcl::math::t_test

```cpp
test_result t_test(span<const double> a, double mu = 0,                                     // (1)
                   alternative h = alternative::two_sided);
test_result t_test(span<const double> a, span<const double> b,                              // (2)
                   bool equal_variance = false, alternative h = alternative::two_sided);
```

Student's t tests of means, scipy's `ttest_1samp` and `ttest_ind`. The header is `sgcl/math/hypothesis.h`.

1. One sample against the mean μ: t = (x̄ − μ) / (s / √n), with n − 1 degrees of freedom.
2. Two independent samples: by default Welch's test, which does not assume equal variances, t = (x̄ − ȳ) /
   √(s_a²/n_a + s_b²/n_b) with the Welch–Satterthwaite degrees of freedom (not whole in general; 1 when both
   samples are constant, as scipy gives it: t is then ±infinity and p 0 or 1, or NaN for equal constants); with
   `equal_variance`, Student's test with the variance pooled and n_a + n_b − 2 degrees.

- (1–2) The p-value is the [student_t](student_t.md) distribution's tail beyond t, both tails for `two_sided`. A
  sample of fewer than two values gives NaN for t and p.

## How it works

Each sample is read twice: a pass for the mean, a second for the sum of squared deviations with the correction of the
mean's rounding, so a sample of large values with a small spread keeps its digits. No allocation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the samples |
| `mu` | the mean tested against; 0 by default |
| `equal_variance` | Student's pooled test instead of Welch's; false by default |
| `h` | the [alternative](alternative.md) |

## Return value

The [test_result](test_result.md): t, the p-value and the degrees of freedom.

## Complexity

Linear in the samples.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    vector<double> control = {20.1, 19.8, 21.3, 20.5, 19.9, 20.7, 20.2, 21.0};
    vector<double> treated = {21.4, 22.0, 20.9, 22.5, 21.8, 21.1, 22.3};
    auto welch = math::t_test(control, treated);
    auto student = math::t_test(control, treated, true);
    println("{:.4f} {:.6f} {:.3f}", welch.statistic, welch.p_value, welch.df);
    println("{:.4f} {:.6f} {}", student.statistic, student.p_value, student.df);
    println("{:.6f}", math::t_test(control, 20.0).p_value);
}
```

Output:

```text
-4.3089 0.000988 12.149
-4.3468 0.000792 13
0.053729
```

## See also

- [t_test_paired](t_test_paired.md): the differences of pairs
- [mann_whitney](mann_whitney.md): without assuming normal samples
- [student_t](student_t.md)
- [README: math](README.md)
