[sgcl](../../README.md) › [core](../README.md)

# sgcl::bfloat16

```cpp
#include <sgcl/core/float16.h>   // not in <sgcl/core.h>

namespace sgcl {
    class bfloat16;
}
```

`bfloat16` is bfloat16 (brain floating point): a floating-point value in 16 bits, the upper 16 bits of a binary32: 1 sign bit, 8 exponent bits, 7 fraction bits; 8 significant bits (2 decimal digits) over float's whole range, from 9.2e-41 (the least subnormal; 1.2e-38 the least normal) to 3.39e+38, infinities and NaNs.
The format of the weights and activations of machine-learning models, where float's range matters more than its digits. It is a storage type: its arithmetic is done in `float` and rounded back to the
nearest value, ties to even, which for `+`, `-`, `*` and `/` is the correctly rounded result of the 16-bit
operation (a float holds more than twice the digits and two more). Widening to `float` (and on to `double`) is
implicit and exact, narrowing explicit, as C++23 ranks the standard's `std::bfloat16_t`.

Always the library's own type, never an alias of `std::bfloat16_t`: a class of 16 bits keeps one calling convention
in the compiled library whatever standard a program is built with, where `std::bfloat16_t` (passed in a
floating-point register) exists only from C++23 and only where the compiler has it. Where it does, a
`std::bfloat16_t` converts to a `bfloat16` implicitly and back explicitly. Its text is the shortest that reads back as the
value, as `std::to_chars` writes a float: `0.1`, not `0.0999755859375`.

## Rules

- A value of two bytes: trivially copyable, no constructor runs for `bfloat16 x;` (its bits are left as a `float`'s
  would be); `bfloat16{}` is zero.
- Any arithmetic value constructs one, explicitly, rounded once from its exact value: a `double` is not read
  through `float`, which would round twice.
- An operation with an integer makes the integer a `bfloat16` first (as C++ converts it for `std::bfloat16_t`); with a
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
| [(constructor)](bfloat16.md) | the value of a number rounded to the nearest, or read from a literal's text |
| [from_bits](from_bits.md) | the value with these bits |
| [bits](bits.md) | the 16 bits |
| [operator float](operator_conv.md) | the value as a `float`, exact |

## Non-member functions

| Function | Description |
|---|---|
| [operator+, operator-, operator*, operator/](operator_arith.md) | the arithmetic, rounded to the nearest; the compound assignments, `++`, `--`, the signs |
| [operator==, operator\<=\>](operator_cmp.md) | compare as floating-point values: `-0 == +0`, a NaN unordered |
| [to_string](to_string.md) | the shortest text that reads back as the value |
| [parse](../parse.md) | a value from its text (`parse<bfloat16>`) |
| [convert](../convert.md) | many values to `float` and back at once |

## Specializations

| Specialization | Definition |
|---|---|
| `numeric_limits<bfloat16>` | `digits` 8, `digits10` 2, `max_digits10` 4, `min_exponent` -125, `max_exponent` 128 (float's); `min()` 1.2e-38, `max()` 3.39e+38, `lowest()` -3.39e+38, `epsilon()` 0.0078, `denorm_min()` 9.2e-41; not one of IEEE 754's formats (`is_iec559` false), round to nearest |
| `std::hash<bfloat16>` | the hash of the bits, `-0` as `+0` (equal values hash alike) |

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
    // the weights of a layer, half the memory of floats
    vector<float> weights = {0.123456f, -1.5f, 3.14159f, 1e-20f};
    vector<bfloat16> stored(weights.size());
    convert(weights, stored);
    println("{}", stored);

    // float's range, 8 bits of precision
    println("{} {}", bfloat16(1e30), bfloat16(1.004));
    println("{} {}", std::numeric_limits<bfloat16>::max(), std::numeric_limits<bfloat16>::epsilon());
}
```

Output:

```text
[0.1235, -1.5, 3.14, 1e-20]
1e+30 1.01
3.39e+38 0.0078
```

## See also

- [float16](../float16/README.md): the other 16-bit format
- [convert](../convert.md): many values at once
- [sgcl::core](../README.md)
