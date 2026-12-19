[sgcl](../../README.md) › [core](../README.md) › [bfloat16](README.md)

# sgcl::to_string (bfloat16)

```cpp
string to_string(bfloat16 value) noexcept;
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
    println("{}", to_string(bfloat16(0.1)));
    println("{}", to_string(bfloat16(99840)));
    println("{}", to_string(bfloat16::from_bits(1)));
    println("{}", to_string(bfloat16(1e10)));
}
```

Output:

```text
0.1
99840
9e-41
1e+10
```

## See also

- [parse](../parse.md): a value from its text
- [sgcl::bfloat16](README.md)
