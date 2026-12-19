[sgcl](../../README.md) › [crypto](../README.md) › [aes_ocb](README.md)

# sgcl::crypto::aes_ocb::aes_ocb

```cpp
explicit aes_ocb(span<const byte> key, size_t tag_size = 16);    // (1)
aes_ocb(aes_ocb&& other) noexcept;                               // (2)
aes_ocb(const aes_ocb&) = delete;                                // (3)
```

1. Sets up `key`, AES-128, AES-192 or AES-256 by its length, its round keys both ways and the table of 34 offsets
   the messages take, and the tag's length every seal adds and every open expects. The path, the processor's
   instructions or the portable code, is chosen here, from the processor alone.
2. Takes the key and the tag's length of `other` over; `other` is overwritten with zeros and holds no key, its
   `key_size()` 0, and any call on it but the assignment and the destructor throws `logic_error`.
3. The key is not copied by accident: a copy of a secret is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `key` | 16, 24 or 32 bytes |
| `tag_size` | the tag's length: 16, 12 or 8 bytes |
| `other` | the object whose key is taken over |

## Complexity

Constant: the key schedule and 34 doublings in GF(2^128).

## Exceptions

- (1) `invalid_argument` when `key` is not 16, 24 or 32 bytes, or `tag_size` is not 16, 12 or 8.
- (2) None.

## Notes

The constructor is for a key whose length the program itself fixes; a key read from a file or a message, whose
length is data, goes through [from_key](from_key.md), which gives an error instead of throwing.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a tag of 12 bytes (the RFC's TAGLEN 96): the empty message seals to the tag alone
    vector<byte> key = encoding::hex::decode("0f0e0d0c0b0a09080706050403020100").value();
    vector<byte> nonce = encoding::hex::decode("bbaa99887766554433221100").value();
    crypto::aes_ocb ocb(key, 12);
    println("{}", encoding::hex::encode(ocb.seal(nonce, vector<byte>())));
    try {
        crypto::aes_ocb odd(key, 10);
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
658521ec68b888031d1eef2b
sgcl::crypto::aes_ocb: a tag of 10 bytes, not 16, 12 or 8
```

## See also

- [from_key](from_key.md): a key that came with data
- [tag_size](tag_size.md): the tag's length
- [clone](clone.md): a copy of the key, made on purpose
- [sgcl::crypto::aes_ocb](README.md)
