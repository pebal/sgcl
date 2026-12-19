[sgcl](../../README.md) › [crypto](../README.md) › [shake256](README.md)

# sgcl::crypto::shake256::of

```cpp
static secret_bytes of(span<const byte> data, size_t n) noexcept;
```

The first `n` bytes of the output over `data`, in one call: a sponge made, `data` absorbed and `n` bytes read, what Go's
`sha3.SumSHAKE256(data, n)` gives. `shake128::of` is the same over SHAKE128. The data is bytes, a text through its
`as_span()`. The bytes are a [secret_bytes](../secret_bytes/README.md), as [read](read.md) gives them. The sponge it
made is zeroed before it returns: its state holds the output's first block, a key when the output is one. Where Keccak
runs its portable road (`SGCL_CRYPTO_PORTABLE`, or arm64 without its SHA3 instructions, and x86-64), the stack under the
call is zeroed too, 2 KB on arm64 and 4 KB elsewhere, once: the permutation's frames keep lanes of the state there.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the input, bytes (a text through `as_span()`) |
| `n` | the number of bytes of output, any |

## Return value

The first `n` bytes of the output.

## Complexity

Linear in `data.size()` and `n`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::hex::encode(crypto::shake128::of(string("abc").as_span(), 32).as_span()));
    println(encoding::hex::encode(crypto::shake256::of(string("abc").as_span(), 64).as_span()));
}
```

Output:

```text
5881092dd818bf5cf8a3ddb793fbcba74097d5c526a6d35f97b83351940f2cc8
483366601360a8771c6863080cc4114d8db44530f8f1e1ee4f94ea37e78b5739d5a15bef186a5386c75744c0527e1faa9f8726e462a12a4feb06bd8801e751e4
```

## See also

- [read](read.md): the output read in pieces
- [sgcl::crypto::shake256](README.md)
