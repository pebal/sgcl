[sgcl](../../README.md) › [crypto](../README.md) › [turboshake128](README.md)

# sgcl::crypto::turboshake128::of

```cpp
static secret_bytes of(span<const byte> data, size_t n, uint8_t domain = 0x1f);
```

The first `n` bytes of the output over `data` in the domain `domain`, in one call. The sponge it made is zeroed before
it returns: its state holds the output's first block, a key when the output is one. Where Keccak runs its portable road
(`SGCL_CRYPTO_PORTABLE`, or arm64 without its SHA3 instructions, and x86-64), the stack under the call is zeroed too, 2
KB on arm64 and 4 KB elsewhere, once: the permutation's frames keep lanes of the state there.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the input, bytes (a text through `as_span()`) |
| `n` | the bytes of output |
| `domain` | a byte of 0x01 to 0x7F |

## Return value

The `n` bytes.

## Complexity

Linear in `data.size()` and `n`.

## Exceptions

`invalid_argument` when `domain` is 0 or above 0x7F.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(
        encoding::hex::encode(crypto::turboshake256::of(string("abc").as_span(), 16).as_span()));
}
```

Output:

```text
63824b1431a7372e85edc022c9d7afdd
```

## See also

- [read](read.md): the output in pieces
- [(turboshake128)](turboshake128.md): the object, for input in pieces
- [sgcl::crypto::turboshake128](README.md)
