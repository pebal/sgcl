[sgcl](../README.md) › [math](README.md)

# sgcl::math::alternative

```cpp
#include <sgcl/math/hypothesis.h>   // or <sgcl/math.h>

namespace sgcl::math {
    enum class alternative : uint8_t {
        two_sided,
        less,
        greater
    };
}
```

The hypothesis a test weighs against the null, scipy's `alternative=`: that the first sample's mean (or its
distribution) differs from the second's or from the value tested, either way, or that it is less, or greater. A
one-sided p-value is half the two-sided one when the difference lies on its side.

| Value | Description |
|---|---|
| `two_sided` | different, either way: the default |
| `less` | the first is smaller |
| `greater` | the first is larger |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    vector<double> a = {5.1, 4.9, 5.6, 5.8, 6.0, 5.4};
    for (auto h : {math::alternative::two_sided, math::alternative::less,
                   math::alternative::greater}) {
        println("{:.4f}", math::t_test(a, 5.0, h).p_value);
    }
}
```

Output:

```text
0.0410
0.9795
0.0205
```

## See also

- [t_test](t_test.md), [t_test_paired](t_test_paired.md), [mann_whitney](mann_whitney.md)
- [README: math](README.md)
