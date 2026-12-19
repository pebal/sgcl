[sgcl](../../README.md) › [crypto](../README.md) › [cshake128](README.md)

# sgcl::crypto::cshake128::of

```cpp
static secret_bytes of(span<const byte> data, size_t n,
                       span<const byte> customization = {}) noexcept;
```

The first `n` bytes of the output over `data` under `customization`, in one call: a sponge made, `data` absorbed, `n`
bytes read. The sponge it made is zeroed before it returns: its state holds the output's first block, a key when the
output is one. Where Keccak runs its portable road (`SGCL_CRYPTO_PORTABLE`, or arm64 without its SHA3 instructions, and
x86-64), the stack under the call is zeroed too, 2 KB on arm64 and 4 KB elsewhere, once: the permutation's frames keep
lanes of the state there.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the input, bytes (a text through `as_span()`) |
| `n` | the bytes of output |
| `customization` | a string of the program's, bytes (a text through `as_span()`) |

## Return value

The `n` bytes.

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
    // SP 800-185's cSHAKE sample #3: cSHAKE256, 64 bytes
    vector<byte> data = encoding::hex::decode("00010203").value();
    println(encoding::hex::encode(
        crypto::cshake256::of(data, 64, string("Email Signature").as_span()).as_span()));
}
```

Output:

```text
d008828e2b80ac9d2218ffee1d070c48b8e4c87bff32c9699d5b6896eee0edd164020e2be0560858d9c00c037e34a96937c561a74c412bb4c746469527281c8c
```

## See also

- [read](read.md): the output in pieces
- [(cshake128)](cshake128.md): the object, for input in pieces
- [sgcl::crypto::cshake128](README.md)
