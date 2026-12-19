[sgcl](../README.md) › [math](README.md)

# sgcl::math::test_result

```cpp
#include <sgcl/math/hypothesis.h>   // or <sgcl/math.h>

namespace sgcl::math {
    struct test_result {
        double statistic = 0;
        double p_value = 1;
        double df = 0;
    };
}
```

`sgcl::math::test_result` is what a statistical test answers: its statistic, the p-value — the probability, were the
null hypothesis true, of a statistic at least as far from it as this one — and the degrees of freedom of the
statistic's distribution where it has them. scipy's tests answer the same three. A sample too small for the test
gives NaN for the statistic and the p-value.

## Member objects

| Member | Description |
|---|---|
| `statistic` | t, χ², D or U, as the test defines it |
| `p_value` | in [0, 1]; NaN when the test has no answer (a sample too small, NaN in the data, samples all tied) |
| `df` | the degrees of freedom of a t or χ² test (Welch's need not be whole); 0 for the tests without them |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    vector<double> a = {5.1, 4.9, 5.6, 5.8, 6.0, 5.4};
    math::test_result r = math::t_test(a, 5.0);
    println("t = {:.4f}, p = {:.4f}, df = {}", r.statistic, r.p_value, r.df);
    vector<double> one = {1.0};
    math::test_result none = math::t_test(one);
    println("{} {} {}", none.statistic, none.p_value, none.df);
}
```

Output:

```text
t = 2.7351, p = 0.0410, df = 5
nan nan 0
```

## See also

- [t_test](t_test.md), [chi_squared_test](chi_squared_test.md), [ks_test](ks_test.md), [mann_whitney](mann_whitney.md)
- [README: math](README.md)
