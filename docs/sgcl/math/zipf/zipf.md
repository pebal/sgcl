[sgcl](../../README.md) › [math](../README.md) › [zipf](README.md)

# sgcl::math::zipf::zipf

```cpp
zipf(double s, double v, uint64_t imax);
```

Makes the distribution of `k` in `0 … imax` with a probability proportional to `(v + k)^-s`, Go's
`rand.NewZipf(r, s, v, imax)`; its constants are computed here, once.

## Parameters

| Parameter | Description |
|---|---|
| `s` | the exponent, above 1 |
| `v` | the offset, 1 or more |
| `imax` | the largest value |

## Complexity

Constant.

## Exceptions

- `domain_error` when `s` is 1 or less, `v` is under 1, or either is not finite.
- `invalid_argument` when the parameters are past what double precision resolves: more than `2^-20` of the draws
  could land on a rank other than their own (`v` too large or `s` too near 1 for `imax`; the bound and its limits are
  on the [zipf](README.md#how-it-works) page).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::zipf z(2, 1, 100);
    println("{} {} {}", z.s(), z.v(), z.imax());
}
```

Output:

```text
2 1 100
```

## See also

- [next_zipf](../random/next_zipf.md)
- [sgcl::math::zipf](README.md)
