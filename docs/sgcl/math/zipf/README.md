[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::zipf

```cpp
#include <sgcl/math/random.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class zipf;
}
```

`sgcl::math::zipf` is the Zipf distribution of Go's `rand.Zipf`: `k` of `0 … imax` with a probability proportional to
`(v + k)^-s`, for `s` above 1 and `v` of 1 or more. The ranks of words in a text, of pages by their visits, of keys
by how often a cache is asked for them: what a load test draws to look like real traffic. A value of a few doubles,
its constants made once by the constructor; [random::next_zipf](../random/next_zipf.md) draws from it by Hörmann and
Derflinger's rejection-inversion, one uniform variate and one power a draw on the average, no table.

## How it works

The constructor computes the hat's constants once: `h(x) = (v + x)^-s`, its integral `H(x) = (v + x)^(1-s) / (1-s)`,
the ends of the area a draw is taken from (`H(imax + 1/2)` and `H(1/2) - h(0)`) and the squeeze bound of the quick
acceptance; a [draw](../random/next_zipf.md) then inverts `H` at one uniform point and rounds.

All of it is double arithmetic, and the constructor refuses parameters whose arithmetic could put draws on a rank
other than their own. Every operation from the uniform variate to the rank rounds by at most `u = 2^-53` of its result,
so the inverse lands within `u (v + x) (2/(s-1) + 3 ln(v + x) + 2)` of the true `x`, the acceptance test's bound
within `3u (v + k) / (s-1)`, and the share of the draws that may land off their rank is at most

`u (8/(s-1) + 6 ln(v + imax + 1) + 6) S / W`

with `S` the sum of `(v + k)^(1-s)` over the ranks (bounded by `v^(1-s)` and its integral over `[0, imax]`) and `W` the
area drawn from, `h(0)` and the integral of `h` over `[1/2, imax + 1/2]`. When that share reaches `2^-20` (one draw in
a million) the constructor throws `invalid_argument`: the distribution is refused rather than drawn wrong. The bound
grows with `v`, with `imax` and as `s` nears 1. Some of its values:

| Parameters | Accepted up to |
|---|---|
| `v = 1`, `s = 1.01` | `imax` about 2 × 10^8 |
| `v = 1`, `s = 1.1` | `imax` about 3 × 10^9 |
| `v = 1`, `s = 1.2` | `imax` about 2.4 × 10^10 |
| `v = 1`, `s = 1.5` | `imax` about 2.3 × 10^15 |
| `v = 1`, `s >= 1.7` | every `imax` |
| `imax = 10`, `s = 1.0001` | `v` about 10^5 |
| `imax = 10`, `s = 2` | `v` about 7 × 10^7 |
| `imax = 0`, `v = 1` | `s` from 1 + 9.3 × 10^-10 |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](zipf.md) | the distribution of an exponent, an offset and a largest value |

#### Observers

| Function | Description |
|---|---|
| [s](s.md) | the exponent |
| [v](v.md) | the offset |
| [imax](imax.md) | the largest value |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // 1000 keys of a cache, the popular ones asked far more often
    math::zipf keys(1.1, 1, 999);
    math::random r(11);
    int top10 = 0;
    for (int i : range(100000)) {
        top10 += r.next_zipf(keys) < 10;
    }
    println("{}", top10 > 30000);
}
```

Output:

```text
true
```

## See also

- [next_zipf](../random/next_zipf.md)
- [sgcl::math](../README.md)
