[sgcl](../../README.md) › [crypto](../README.md) › [kt128](README.md)

# sgcl::crypto::kt128::of

```cpp
static secret_bytes of(span<const byte> data, size_t n,
                       span<const byte> customization = {});
```

The first `n` bytes of the output over `data` under `customization`, in one call: the chunks of `data` hashed two at a
time where the processor can. The sponge it made is zeroed before it returns: its state holds the output's first block,
a key when the output is one. Where Keccak runs its portable road (`SGCL_CRYPTO_PORTABLE`, or arm64 without its SHA3
instructions, and x86-64), the stack under the call is zeroed too, 2 KB on arm64 and 4 KB elsewhere, once: the
permutation's frames keep lanes of the state there.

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
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 9861 §5: KT128 of ptn(17), the bytes 0, 1, 2 ... 16
    vector<byte> data;
    for (int i : range(17)) {
        data.push_back(byte(i));
    }
    println(encoding::hex::encode(crypto::kt128::of(data, 32).as_span()));
}
```

Output:

```text
6bf75fa2239198db4772e36478f8e19b0f371205f6a9a93a273f51df37122888
```

## See also

- [read](read.md): the output in pieces
- [(kt128)](kt128.md): the object, for input in pieces
- [sgcl::crypto::kt128](README.md)
