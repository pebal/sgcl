[sgcl](../../README.md) › [crypto](../README.md) › [aes_gcm_siv](README.md)

# sgcl::crypto::aes_gcm_siv::aes_gcm_siv

```cpp
explicit aes_gcm_siv(span<const byte> key);    // (1)
aes_gcm_siv(aes_gcm_siv&& other) noexcept;     // (2)
aes_gcm_siv(const aes_gcm_siv&) = delete;      // (3)
```

1. Sets up `key`, the key-generating key of RFC 8452 §4, AES-128 or AES-256 by its length. The path, the processor's
   instructions or the portable code, is chosen here, from the processor alone.
2. Takes the key of `other` over; `other` is overwritten with zeros and holds no key, its `key_size()` 0, and any
   call on it but the assignment and the destructor throws `logic_error`.
3. The key is not copied by accident: a copy of a secret is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `key` | 16 or 32 bytes |
| `other` | the object whose key is taken over |

## Complexity

Constant: the key schedule.

## Exceptions

- (1) `invalid_argument` when `key` is not 16 or 32 bytes.
- (2) None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8452 Appendix C.2: an empty message under the 256-bit key 01 00 ... 00
    vector<byte> key = encoding::hex::decode(
        "0100000000000000000000000000000000000000000000000000000000000000").value();
    vector<byte> nonce = encoding::hex::decode("030000000000000000000000").value();
    crypto::aes_gcm_siv siv(key);
    println(encoding::hex::encode(siv.seal(nonce, vector<byte>())));
    try {
        crypto::aes_gcm_siv wrong(vector<byte>(24));
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
07f5f4169bbf55a8400cd47ea6fd400f
sgcl::crypto::aes_gcm_siv: a key of 24 bytes, not 16 or 32
```

## See also

- [from_key](from_key.md): a key that came with data
- [clone](clone.md): a copy of the key, made on purpose
- [sgcl::crypto::aes_gcm_siv](README.md)
