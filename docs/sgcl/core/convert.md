[sgcl](../README.md) › [core](README.md)

# sgcl::convert

```cpp
#include <sgcl/core/float16.h>   // not in <sgcl/core.h>

namespace sgcl {
    void convert(const slice<const float16>& from, const slice<float>& to);     // (1)
    void convert(const slice<const float>& from, const slice<float16>& to);     // (2)
    void convert(const slice<const bfloat16>& from, const slice<float>& to);    // (3)
    void convert(const slice<const float>& from, const slice<bfloat16>& to);    // (4)
}
```

Many values at once, `from` into `to`, each value as its own conversion makes it: (1) and (3) widen to `float`
exactly, (2) and (4) round to the nearest, ties to even. What a decoder of half-float pixels, a column of a
table or the weights of a model take in one call. A `vector`, an `array` or a `dynamic_array` of the types is
taken as its slice.

## How it works

One pass over the elements, nothing allocated. On arm64 the processor's vector conversions take eight values a
turn (`FCVTL`, `FCVTN` for binary16; a shift into the upper half of a float, and the rounding as integer
operations, for bfloat16); on x86-64 the F16C instructions where the processor has them; the scalar conversions
for the rest and elsewhere. The results are the scalar conversions' bits, NaNs included.

## Parameters

| Parameter | Description |
|---|---|
| `from` | the values |
| `to` | where their conversions go: as many elements as `from` |

## Return value

None.

## Complexity

Linear in the number of values.

## Exceptions

- `length_error` when `from` and `to` differ in size; nothing is written then.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/float16.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<float> light = {0.0f, 0.5f, 1.0f / 3, 65504.0f, 1e6f};
    vector<float16> half(light.size());
    convert(light, half);
    println("{}", half);

    vector<float> back(half.size());
    convert(half, back);
    println("{}", back);

    vector<bfloat16> brain(2);
    println("{}", [&] {
        try {
            convert(light, brain);
            return "converted";
        } catch (const length_error&) {
            return "sizes differ";
        }
    }());
}
```

Output:

```text
[0, 0.5, 0.3333, 65504, inf]
[0, 0.5, 0.33325195, 65504, inf]
sizes differ
```

## See also

- [float16](float16/README.md), [bfloat16](bfloat16/README.md): the types
- [slice](slice/README.md): what the functions take
- [sgcl::core](README.md)
