[sgcl](../../README.md) › [core](../README.md) › [float16](README.md)

# sgcl::to_string (float16)

```cpp
string to_string(float16 value) noexcept;
```

The shortest text that reads back as the value, as `std::to_chars` writes the shortest form of a float: the
fewest characters, the value nearest among them, plain (`%f`) or exponential (`%e`) whichever is shorter,
plain on a tie: `"0.1"`, `"1e+10"`. Infinities are `"inf"` and `"-inf"`, NaNs `"nan"` and `"-nan"`, a negative
zero `"-0"`. [parse](../parse.md) reads every such text back as the same value.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value |

## Return value

The text, a [string](../string/README.md).

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/float16.h>
#include <sgcl/io.h>
#include <cmath>
#include <limits>

using namespace sgcl;

int main() {
    println("{}", to_string(float16(0.1)));
    println("{}", to_string(float16(65504)));
    println("{}", to_string(float16::from_bits(1)));
    println("{}", to_string(-std::numeric_limits<float16>::infinity()));
}
```

Output:

```text
0.1
65504
6e-08
-inf
```

## See also

- [parse](../parse.md): a value from its text
- [sgcl::float16](README.md)
