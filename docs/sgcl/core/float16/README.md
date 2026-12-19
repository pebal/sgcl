[sgcl](../../README.md) › [core](../README.md)

# sgcl::float16

```cpp
#include <sgcl/core/float16.h>   // not in <sgcl/core.h>

namespace sgcl {
    class float16;
}
```

`float16` is IEEE 754 binary16: a floating-point value in 16 bits, 1 sign bit, 5 exponent bits, 10 fraction bits; 11 significant bits (3 decimal digits), from 6e-08 (the least subnormal; 6.1e-05 the least normal) to 65504, infinities and NaNs.
The format of half-precision images (OpenEXR, the float formats of TIFF), GPU buffers, the weights of models, CBOR and Arrow. It is a storage type: its arithmetic is done in `float` and rounded back to the
nearest value, ties to even, which for `+`, `-`, `*` and `/` is the correctly rounded result of the 16-bit
operation (a float holds more than twice the digits and two more). Widening to `float` (and on to `double`) is
implicit and exact, narrowing explicit, as C++23 ranks the standard's `std::float16_t`.

Always the library's own type, never an alias of `std::float16_t`: a class of 16 bits keeps one calling convention
in the compiled library whatever standard a program is built with, where `std::float16_t` (passed in a
floating-point register) exists only from C++23 and only where the compiler has it. Where it does, a
`std::float16_t` converts to a `float16` implicitly and back explicitly. Its text is the shortest that reads back as the
value, as `std::to_chars` writes a float: `0.1`, not `0.0999755859375`.

## Rules

- A value of two bytes: trivially copyable, no constructor runs for `float16 x;` (its bits are left as a `float`'s
  would be); `float16{}` is zero.
- Any arithmetic value constructs one, explicitly, rounded once from its exact value: a `double` is not read
  through `float`, which would round twice.
- An operation with an integer makes the integer a `float16` first (as C++ converts it for `std::float16_t`); with a
  `float` or a `double` the result is that type, and a compound assignment rounds it back.

## How it works

The conversions of a value are inline: on arm64 the processor's own (`FCVT`, in every ARMv8.0 core) for
binary16, a few integer operations for bfloat16 (its bits are a float's upper half) and elsewhere; no table and no
call. The text and the reading are the library's (one call each, nothing allocated but the `string` of
`to_string`): the reading takes the decimal's nearest `double` and, only when that lands exactly halfway between
two 16-bit values, compares the text's digits with that point to decide the side. [convert](../convert.md)
turns many values at once with the processor's vector instructions.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](float16.md) | the value of a number rounded to the nearest, or read from a literal's text |
| [from_bits](from_bits.md) | the value with these bits |
| [bits](bits.md) | the 16 bits |
| [operator float](operator_conv.md) | the value as a `float`, exact |

## Non-member functions

| Function | Description |
|---|---|
| [operator+, operator-, operator*, operator/](operator_arith.md) | the arithmetic, rounded to the nearest; the compound assignments, `++`, `--`, the signs |
| [operator==, operator\<=\>](operator_cmp.md) | compare as floating-point values: `-0 == +0`, a NaN unordered |
| [to_string](to_string.md) | the shortest text that reads back as the value |
| [parse](../parse.md) | a value from its text (`parse<float16>`) |
| [convert](../convert.md) | many values to `float` and back at once |

## Specializations

| Specialization | Definition |
|---|---|
| `numeric_limits<float16>` | `digits` 11, `digits10` 3, `max_digits10` 5, `min_exponent` -13, `max_exponent` 16; `min()` 6.1e-05, `max()` 65504, `lowest()` -65504, `epsilon()` 0.000977, `denorm_min()` 6e-08; IEEE 754 (`is_iec559`), round to nearest |
| `std::hash<float16>` | the hash of the bits, `-0` as `+0` (equal values hash alike) |

`txt::format` and `println` write it by `{}` as [to_string](to_string.md) does, and with a form or a
precision (`{:.3f}`, `{:e}`) as the `float` it widens to.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/float16.h>
#include <sgcl/io.h>
#include <cmath>
#include <limits>

using namespace sgcl;

int main() {
    // a buffer of half floats, as a GPU or an EXR file keeps them
    vector<float16> pixels;
    for (int i : range(4)) {
        pixels.push_back(float16(0.1 * i));
    }
    println("{}", pixels);

    // the arithmetic of binary16: each result rounded to 11 bits
    float16 sum{};
    for (int i : range(10)) {
        sum += float16(0.1);
    }
    println("{} {}", sum, float(sum) == 1.0f);
    println("{} {}", std::numeric_limits<float16>::max(), std::numeric_limits<float16>::epsilon());
}
```

Output:

```text
[0, 0.1, 0.2, 0.3]
1 true
65504 0.000977
```

## See also

- [bfloat16](../bfloat16/README.md): the other 16-bit format
- [convert](../convert.md): many values at once
- [sgcl::core](../README.md)
