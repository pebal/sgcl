[sgcl](../../README.md) › [math](../README.md) › [random](README.md)

# sgcl::math::random::next_zipf

```cpp
uint64_t next_zipf(const zipf& z) noexcept;
```

A variate of the [Zipf distribution](../zipf/README.md) `z`, Go's `rand.Zipf`'s `Uint64`: `k` of `0 … imax` with a
probability proportional to `(v + k)^-s`, the rank of a word, a page or a key of a cache. Hörmann and Derflinger's
rejection-inversion: one uniform variate and one power a draw on the average.

## How it works

The hat is `h(x) = (v + x)^-s`, which bounds each `k`'s weight by the area under it over `k ± 1/2`. A uniform
variate picks a point of that area between the constants the constructor made, the area's inverse turns it into an
`x`, and `x` rounded is `k`: kept at once when `x` lies close enough under `k` (a bound made once, exact at `k = 1`),
otherwise kept when the point falls in the part of `k`'s area that its weight covers, which costs two powers more. A
draw is refused with a probability of a few percent at most; a refused draw takes the next uniform variate. Nothing is
allocated and nothing is kept between calls; the same seed gives the same ranks as Go's `rand.Zipf`. Parameters whose
double arithmetic could misplace draws never reach this function: the [constructor](../zipf/zipf.md) refuses them.

## Parameters

| Parameter | Description |
|---|---|
| `z` | the distribution |

## Return value

A rank, `0` to `z.imax()`.

## Complexity

Constant on the average.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::random r(3);
    math::zipf z(1.5, 1, 999);
    int zeros = 0, past = 0;
    for (int i : range(100000)) {
        uint64_t k = r.next_zipf(z);
        zeros += k == 0;
        past += k > 999;
    }
    println("{} {}", zeros > 30000 && zeros < 45000, past);
}
```

Output:

```text
true 0
```

## See also

- [zipf](../zipf/README.md)
- [sgcl::math::random](README.md)
