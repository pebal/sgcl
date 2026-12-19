[sgcl](../../README.md) › [math](../README.md) › [random](README.md)

# sgcl::math::random::sample

```cpp
vector<size_t> sample(size_t n, size_t k);                                 // (1)
template<std::ranges::random_access_range R>
vector<std::ranges::range_value_t<R>> sample(const R& range, size_t k);    // (2)
```

`k` distinct ones, every set of `k` as likely and in a random order, Python's `random.sample`: the hosts to probe,
the rows of a check, the users of a test.

1. Indexes of `0 … n - 1`: a partial Fisher-Yates over a permutation when `k` is a large part of `n`, Floyd's
   algorithm (`k` draws, a set of what was taken) when it is not, so that `sample(1'000'000'000, 5)` makes no
   billion of anything.
2. Copies of elements of the range, at the indexes (1) draws.

## Parameters

| Parameter | Description |
|---|---|
| `n` | how many there are to take from |
| `k` | how many to take |
| `range` | the elements |

## Return value

The `k` indexes or elements, a new vector.

## Complexity

Linear in `k` (Floyd's, with a set of what was taken) or in `n` (the permutation).

## Exceptions

- `domain_error` when `k` is past `n` or the range's size.
- (2) What the copy of an element throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::random r(9);
    auto five = r.sample(1000000000, 5);
    println("{}", five.size());
    vector<string> hosts = {"a", "b", "c", "d"};
    auto two = r.sample(hosts, 2);
    println("{} {}", two.size(), two[0] != two[1]);
}
```

Output:

```text
5
2 true
```

## See also

- [shuffle](shuffle.md), [permutation](permutation.md)
- [sgcl::math::random](README.md)
