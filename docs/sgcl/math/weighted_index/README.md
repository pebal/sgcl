[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::weighted_index

```cpp
#include <sgcl/math/random.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class weighted_index;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::weighted_index` is a set of weights made once into Walker's alias table (Vose's construction), so that
[random::next_weighted](../random/next_weighted.md) draws an index in proportion to them in constant time: one column
of the table and one coin, whatever the number of weights. For the many draws of a weighted load balancer, a
simulation or the mix of a test's traffic; a draw now and then takes the weights themselves,
`r.next_weighted(weights)`. C++'s `std::discrete_distribution` and Python's `random.choices` are the same
distribution; Go's standard library has none.

## Rules

- **A handle.** One word to the table: copies share it, and nothing changes it once it is made, so any number of
  threads draw from it at once, each with its own [random](../random/README.md).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](weighted_index.md) | the table of weights |

#### Observers

| Function | Description |
|---|---|
| [size](size.md) | the number of weights |
| [probability](probability.md) | the probability of an index: its weight over the sum |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // three servers, the second twice the others' share
    vector<double> weights = {1, 2, 1};
    math::weighted_index servers(weights);
    math::random r(5);
    int counts[3] = {};
    for (int i : range(100000)) {
        ++counts[r.next_weighted(servers)];
    }
    println("{}", counts[1] > 48000 && counts[1] < 52000);
}
```

Output:

```text
true
```

## See also

- [next_weighted](../random/next_weighted.md)
- [sgcl::math](../README.md)
