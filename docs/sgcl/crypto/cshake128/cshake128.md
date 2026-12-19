[sgcl](../../README.md) › [crypto](../README.md) › [cshake128](README.md)

# sgcl::crypto::cshake128::cshake128

```cpp
explicit cshake128(span<const byte> customization = {},
                   span<const byte> function_name = {}) noexcept;
```

Makes a sponge with its input open, the customization and the function name absorbed (SP 800-185 §3.3: bytepad of
their encodings to a block), the domain bits `00`. Both empty, the sponge is SHAKE128's, as the standard says. The
function name is for the functions NIST defines on cSHAKE; a program gives the customization alone.

## Parameters

| Parameter | Description |
|---|---|
| `customization` | a string of the program's, bytes (a text through `as_span()`), any length |
| `function_name` | a NIST function's name; empty for every other use |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // the customization separates; with neither, SHAKE128
    println("{}", crypto::cshake128::of(string("x").as_span(), 16) ==
                      crypto::shake128::of(string("x").as_span(), 16));
    println("{}", crypto::cshake128::of(string("x").as_span(), 16, string("app").as_span()) ==
                      crypto::shake128::of(string("x").as_span(), 16));
}
```

Output:

```text
true
false
```

## See also

- [update](update.md): absorbs bytes
- [reset](reset.md): back to what the constructor made
- [sgcl::crypto::cshake128](README.md)
